#include "PCH.h"

#include "Config.h"
#include "Gs.h"
#include "MathUtil.h"

namespace
{
	// ---------------------------------------------------------------- logging
	std::mutex    g_logMutex;
	std::ofstream g_logFile;

	void Log(const char* a_msg)
	{
		std::lock_guard lock(g_logMutex);
		if (g_logFile.is_open()) {
			g_logFile << a_msg << '\n';
			g_logFile.flush();
		}
	}

	template <class... Args>
	void Logf(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		Log(std::format(a_fmt, std::forward<Args>(a_args)...).c_str());
	}

	void OpenLog()
	{
		if (auto dir = SKSE::log::log_directory()) {
			g_logFile.open(*dir / "GrassCollisionNG.log", std::ios::trunc);
		}
	}

	// ---------------------------------------------------------------- state
	Settings g_cfg;

	struct Snapshot
	{
		std::array<std::array<float, 4>, Gs::kMaxActors> actors{};
		int                                              count = 0;
		std::uint64_t                                    version = 0;
	};

	std::mutex        g_snapMutex;
	Snapshot          g_snap;
	std::atomic_bool  g_collectPending{ false };
	std::atomic_bool  g_disabled{ false };

	// Camera matrix convention (worked out once, from the camera's own position and axes).
	bool g_conventionKnown = false;
	bool g_transpose = false;
	int  g_conventionFailures = 0;

	Gs::FrameData g_frame{};
	MathUtil::Mat4 g_lastMatrix{};
	std::uint64_t g_lastSnapVersion = ~0ull;
	std::uint64_t g_frameVersion = 0;
	bool g_loggedFirstBind = false;

	// ---------------------------------------------------------------- actors (main thread)
	void CollectActors()
	{
		struct Candidate
		{
			float                dist2;
			std::array<float, 4> v;
		};
		std::vector<Candidate> cands;

		auto* player = RE::PlayerCharacter::GetSingleton();
		const auto* cell = player ? player->GetParentCell() : nullptr;

		if (player && player->Is3DLoaded() && cell && !cell->IsInteriorCell()) {
			const auto origin = player->GetPosition();

			auto consider = [&](RE::Actor* a_actor) {
				if (!a_actor || !a_actor->Is3DLoaded()) {
					return;
				}
				if (!g_cfg.affectDeadBodies && a_actor->IsDead()) {
					return;
				}
				if (a_actor->IsInMidair()) {
					return;
				}
				const auto  pos = a_actor->GetPosition();
				const float dx = pos.x - origin.x;
				const float dy = pos.y - origin.y;
				const float dz = pos.z - origin.z;
				const float d2 = dx * dx + dy * dy + dz * dz;
				if (d2 > g_cfg.maxDistance * g_cfg.maxDistance) {
					return;
				}
				const float scale = std::clamp(a_actor->GetScale(), 0.5f, 3.0f);
				cands.push_back({ d2, { pos.x, pos.y, pos.z, g_cfg.radius * scale } });
			};

			if (g_cfg.affectPlayer) {
				consider(player);
			}
			if (g_cfg.affectNPCs) {
				if (auto* lists = RE::ProcessLists::GetSingleton()) {
					for (auto& handle : lists->highActorHandles) {
						auto actor = handle.get();
						if (actor && actor.get() != player) {
							consider(actor.get());
						}
					}
				}
			}
		}

		std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) { return a.dist2 < b.dist2; });

		Snapshot next;
		const int limit = (g_cfg.maxActors < Gs::kMaxActors) ? g_cfg.maxActors : Gs::kMaxActors;
		for (const auto& c : cands) {
			if (next.count >= limit) {
				break;
			}
			next.actors[static_cast<std::size_t>(next.count++)] = c.v;
		}

		std::lock_guard lock(g_snapMutex);
		next.version = g_snap.version + 1;
		g_snap = next;
	}

	void QueueCollect()
	{
		bool expected = false;
		if (g_collectPending.compare_exchange_strong(expected, true)) {
			SKSE::GetTaskInterface()->AddTask([]() {
				CollectActors();
				g_collectPending = false;
			});
		}
	}

	// ---------------------------------------------------------------- per-frame data (render side)
	// Returns true if g_frame is ready to use for this draw.
	bool UpdateFrame()
	{
		Snapshot snap;
		{
			std::lock_guard lock(g_snapMutex);
			snap = g_snap;
		}
		if (snap.count == 0) {
			return false;
		}

		auto* cam = RE::Main::WorldRootCamera();
		if (!cam) {
			return false;
		}

		MathUtil::Mat4 stored{};
		{
			const auto& m = cam->GetRuntimeData().worldToCam;
			for (int r = 0; r < 4; ++r) {
				for (int c = 0; c < 4; ++c) {
					stored[static_cast<std::size_t>(r * 4 + c)] = static_cast<double>(m[r][c]);
				}
			}
		}

		if (!g_conventionKnown) {
			MathUtil::CameraProbe probe{};
			probe.pos[0] = cam->world.translate.x;
			probe.pos[1] = cam->world.translate.y;
			probe.pos[2] = cam->world.translate.z;
			for (int k = 0; k < 3; ++k) {
				for (int r = 0; r < 3; ++r) {
					probe.axes[k][r] = static_cast<double>(cam->world.rotate.entry[r][k]);
				}
			}
			const int orient = MathUtil::DetectOrientation(stored, probe);
			if (orient < 0) {
				if (++g_conventionFailures == 600) {
					Log("GrassCollisionNG: could not make sense of the camera matrix after many attempts; turning the effect off.");
					g_disabled = true;
				}
				return false;
			}
			g_transpose = (orient == 1);
			g_conventionKnown = true;
			Logf("GrassCollisionNG: camera matrix convention detected ({}).", g_transpose ? "transposed" : "column-vector");
		}

		const MathUtil::Mat4 vp = g_transpose ? MathUtil::Transpose(stored) : stored;

		if (vp != g_lastMatrix || snap.version != g_lastSnapVersion) {
			MathUtil::Mat4 inv{};
			if (!MathUtil::Invert(vp, inv)) {
				return false;
			}
			for (std::size_t i = 0; i < 16; ++i) {
				g_frame.vp[i] = static_cast<float>(vp[i]);
				g_frame.invVp[i] = static_cast<float>(inv[i]);
			}
			g_frame.params0[0] = static_cast<float>(snap.count);
			g_frame.params0[1] = g_cfg.bladeHeight;
			g_frame.params0[2] = g_cfg.pushStrength;
			g_frame.params0[3] = g_cfg.flattenStrength;
			g_frame.params1[0] = g_cfg.heightExponent;
			g_frame.params1[1] = g_cfg.bladeHeight * 3.0f;  // ignore anything far above the feet
			g_frame.params1[2] = 70.0f;                     // ...or well below them
			g_frame.params1[3] = 0.0f;
			for (std::size_t i = 0; i < Gs::kMaxActors; ++i) {
				for (std::size_t j = 0; j < 4; ++j) {
					g_frame.actors[i][j] = snap.actors[i][j];
				}
			}
			g_lastMatrix = vp;
			g_lastSnapVersion = snap.version;
			g_frame.version = ++g_frameVersion;
		}
		return true;
	}

	// ---------------------------------------------------------------- hooks
	void* RenderContext()
	{
		return RE::BSGraphics::Renderer::GetSingleton()->GetRuntimeData().context;
	}

	void OnGrassSetup()
	{
		if (g_disabled) {
			return;
		}

		QueueCollect();
		if (!UpdateFrame()) {
			return;
		}

		auto* vs = RE::BSGraphics::RendererShadowState::GetSingleton()->GetRuntimeData().currentVertexShader;
		if (!vs || vs->byteCodeSize == 0) {
			return;
		}

		if (Gs::Bind(RE::BSGraphics::Renderer::GetDevice(), RenderContext(), vs->rawBytecode, vs->byteCodeSize, g_frame)) {
			if (!g_loggedFirstBind) {
				g_loggedFirstBind = true;
				Log("GrassCollisionNG: grass collision is active (first grass draw affected).");
			}
		}
	}

	void OnGrassRestore()
	{
		Gs::Unbind(RenderContext());
	}

	using SetupGeometry_t = void (*)(RE::BSShader*, RE::BSRenderPass*, std::uint32_t);
	using RestoreTechnique_t = void (*)(RE::BSShader*, std::uint32_t);

	std::uintptr_t g_origSetupGeometry = 0;
	std::uintptr_t g_origRestoreGeometry = 0;
	std::uintptr_t g_origRestoreTechnique = 0;

	void SetupGeometryThunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
	{
		reinterpret_cast<SetupGeometry_t>(g_origSetupGeometry)(a_shader, a_pass, a_flags);
		OnGrassSetup();
	}

	void RestoreGeometryThunk(RE::BSShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
	{
		reinterpret_cast<SetupGeometry_t>(g_origRestoreGeometry)(a_shader, a_pass, a_flags);
		OnGrassRestore();
	}

	void RestoreTechniqueThunk(RE::BSShader* a_shader, std::uint32_t a_technique)
	{
		reinterpret_cast<RestoreTechnique_t>(g_origRestoreTechnique)(a_shader, a_technique);
		OnGrassRestore();
	}

	void InstallHooks()
	{
		if (REL::Module::IsVR()) {
			Log("GrassCollisionNG: Skyrim VR is not supported.");
			return;
		}

		// Same vtable slots Community Shaders uses for BSGrassShader (SetupGeometry = 0x6), plus the
		// matching Restore calls (0x7 and 0x3) so the geometry shader never stays bound.
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSGrassShader[0] };
		g_origRestoreTechnique = vtbl.write_vfunc(0x3, reinterpret_cast<std::uintptr_t>(&RestoreTechniqueThunk));
		g_origRestoreGeometry = vtbl.write_vfunc(0x7, reinterpret_cast<std::uintptr_t>(&RestoreGeometryThunk));
		g_origSetupGeometry = vtbl.write_vfunc(0x6, reinterpret_cast<std::uintptr_t>(&SetupGeometryThunk));

		Logf("GrassCollisionNG: hooks installed (game {}).", REL::Module::get().version().string("."));
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	OpenLog();
	Log("GrassCollisionNG 0.1.0 loading");

	g_cfg = LoadSettings("Data/SKSE/Plugins/GrassCollisionNG.ini");
	Logf("settings: enabled={} radius={} bladeHeight={} push={} flatten={} maxActors={}",
		g_cfg.enabled, g_cfg.radius, g_cfg.bladeHeight, g_cfg.pushStrength, g_cfg.flattenStrength, g_cfg.maxActors);

	if (!g_cfg.enabled) {
		Log("disabled in the ini, doing nothing");
		return true;
	}

	Gs::SetLogger(&Log);

	SKSE::GetMessagingInterface()->RegisterListener([](SKSE::MessagingInterface::Message* a_msg) {
		if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
			InstallHooks();
		}
	});

	return true;
}
