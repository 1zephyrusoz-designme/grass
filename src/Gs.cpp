#include "Gs.h"

#include <d3d11.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace Gs
{
	namespace
	{
		LogFn g_log = nullptr;

		void Log(const std::string& a_msg)
		{
			if (g_log) {
				g_log(a_msg.c_str());
			}
		}

		struct Param
		{
			std::string                  name;
			UINT                         index = 0;
			UINT                         reg = 0;
			BYTE                         mask = 0;
			D3D_REGISTER_COMPONENT_TYPE  type = D3D_REGISTER_COMPONENT_FLOAT32;
			D3D_NAME                     sv = D3D_NAME_UNDEFINED;
			int                          comps = 0;
		};

		struct Entry
		{
			ComPtr<ID3D11GeometryShader> gs;
			bool                         failed = false;
			std::size_t                  size = 0;
		};

		std::unordered_map<const void*, Entry> g_cache;
		ComPtr<ID3D11Buffer>                   g_cb;
		ID3D11Device*                          g_cbDevice = nullptr;
		std::uint64_t                          g_uploadedVersion = ~0ull;
		bool                                   g_bound = false;

		constexpr std::size_t kCbSize = offsetof(FrameData, version);
		static_assert(kCbSize % 16 == 0, "constant buffer size must be a multiple of 16");

		bool EqualNoCase(const std::string& a, const std::string& b)
		{
			return a.size() == b.size() && _stricmp(a.c_str(), b.c_str()) == 0;
		}

		std::string TypeName(D3D_REGISTER_COMPONENT_TYPE a_type, int a_comps)
		{
			const char* base = "float";
			if (a_type == D3D_REGISTER_COMPONENT_UINT32) {
				base = "uint";
			} else if (a_type == D3D_REGISTER_COMPONENT_SINT32) {
				base = "int";
			}
			std::string s = base;
			if (a_comps > 1) {
				s += std::to_string(a_comps);
			}
			return s;
		}

		std::string SemanticOf(const Param& a_p)
		{
			if (a_p.sv == D3D_NAME_POSITION && a_p.index == 0) {
				return "SV_Position";
			}
			return a_p.name + std::to_string(a_p.index);
		}

		bool ReadSignature(const void* a_bytecode, std::size_t a_size, bool a_inputs, std::vector<Param>& a_out)
		{
			ComPtr<ID3D11ShaderReflection> refl;
			if (FAILED(D3DReflect(a_bytecode, a_size, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(refl.GetAddressOf())))) {
				return false;
			}
			D3D11_SHADER_DESC sd{};
			if (FAILED(refl->GetDesc(&sd))) {
				return false;
			}
			const UINT count = a_inputs ? sd.InputParameters : sd.OutputParameters;
			for (UINT i = 0; i < count; ++i) {
				D3D11_SIGNATURE_PARAMETER_DESC d{};
				const HRESULT hr = a_inputs ? refl->GetInputParameterDesc(i, &d) : refl->GetOutputParameterDesc(i, &d);
				if (FAILED(hr)) {
					return false;
				}
				Param p;
				p.name = d.SemanticName ? d.SemanticName : "";
				p.index = d.SemanticIndex;
				p.reg = d.Register;
				p.mask = d.Mask;
				p.type = d.ComponentType;
				p.sv = d.SystemValueType;
				p.comps = std::popcount(static_cast<unsigned>(d.Mask));
				if (d.Stream != 0) {
					continue;
				}
				a_out.push_back(std::move(p));
			}
			return true;
		}

		bool ContiguousMask(BYTE a_mask)
		{
			if (a_mask == 0) {
				return false;
			}
			const unsigned shifted = static_cast<unsigned>(a_mask) >> std::countr_zero(static_cast<unsigned>(a_mask));
			return (shifted & (shifted + 1)) == 0;
		}

		std::string BuildSource(const std::vector<Param>& a_params, std::size_t a_posIndex)
		{
			std::string s;
			s += "struct V\n{\n";
			for (std::size_t i = 0; i < a_params.size(); ++i) {
				s += "\t" + TypeName(a_params[i].type, a_params[i].comps) + " m" + std::to_string(i) + " : " + SemanticOf(a_params[i]) + ";\n";
			}
			s += "};\n";
			s += R"HLSL(
cbuffer GC : register(b0)
{
	row_major float4x4 VP;
	row_major float4x4 InvVP;
	float4 P0;   // x = actor count, y = blade height, z = push, w = flatten
	float4 P1;   // x = height exponent, y = max height above feet, z = max below feet
	float4 Actors[16];
};

float4 Displace(float4 clip)
{
	float4 wp = mul(InvVP, clip);
	if (abs(wp.w) < 1e-6)
		return clip;
	float3 w = wp.xyz / wp.w;
	float3 d = float3(0.0, 0.0, 0.0);
	uint n = (uint)P0.x;
	[loop] for (uint a = 0; a < n; ++a)
	{
		float4 act = Actors[a];
		float rel = w.z - act.z;
		if (rel > P1.y || rel < -P1.z)
			continue;
		float2 dxy = w.xy - act.xy;
		float dist = length(dxy);
		if (dist >= act.w)
			continue;
		float t = 1.0 - dist / act.w;
		float infl = t * t * (3.0 - 2.0 * t);
		float h = saturate(rel / P0.y);
		float amt = infl * pow(h, P1.x);
		float2 dir = (dist > 1e-3) ? (dxy / dist) : float2(1.0, 0.0);
		d.xy += dir * (amt * P0.z);
		d.z -= amt * P0.w;
	}
	return clip + mul(VP, float4(d, 0.0));
}

[maxvertexcount(3)]
void main(triangle V input[3], inout TriangleStream<V> stream)
{
	[unroll] for (uint i = 0; i < 3; ++i)
	{
		V o = input[i];
)HLSL";
			s += "\t\to.m" + std::to_string(a_posIndex) + " = Displace(input[i].m" + std::to_string(a_posIndex) + ");\n";
			s += "\t\tstream.Append(o);\n\t}\n\tstream.RestartStrip();\n}\n";
			return s;
		}

		// Checks that every parameter shows up in `a_sig` at the same register with the same mask.
		bool SignatureMatches(const std::vector<Param>& a_wanted, const std::vector<Param>& a_sig, const char* a_what)
		{
			for (const auto& w : a_wanted) {
				const auto it = std::find_if(a_sig.begin(), a_sig.end(), [&](const Param& p) {
					return EqualNoCase(p.name, w.name) && p.index == w.index;
				});
				if (it == a_sig.end()) {
					Log(std::string("  mismatch (") + a_what + "): " + w.name + std::to_string(w.index) + " missing");
					return false;
				}
				if (it->reg != w.reg || it->mask != w.mask) {
					Log(std::string("  mismatch (") + a_what + "): " + w.name + std::to_string(w.index) +
						" register " + std::to_string(it->reg) + "/mask " + std::to_string(it->mask) +
						" but the vertex shader has register " + std::to_string(w.reg) + "/mask " + std::to_string(w.mask));
					return false;
				}
			}
			return true;
		}

		bool TryBuild(ID3D11Device* a_dev, std::vector<Param> a_params, std::size_t a_posIndex, ComPtr<ID3D11GeometryShader>& a_out)
		{
			const std::string src = BuildSource(a_params, a_posIndex);
			ComPtr<ID3DBlob> blob;
			ComPtr<ID3DBlob> errors;
			const HRESULT hr = D3DCompile(src.data(), src.size(), "GrassCollisionGS", nullptr, nullptr, "main", "gs_5_0",
				D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.GetAddressOf(), errors.GetAddressOf());
			if (FAILED(hr)) {
				Log("  HLSL compile failed: " + std::string(errors ? static_cast<const char*>(errors->GetBufferPointer()) : "(no message)"));
				return false;
			}

			std::vector<Param> gsIn;
			std::vector<Param> gsOut;
			if (!ReadSignature(blob->GetBufferPointer(), blob->GetBufferSize(), true, gsIn) ||
				!ReadSignature(blob->GetBufferPointer(), blob->GetBufferSize(), false, gsOut)) {
				Log("  could not reflect the generated geometry shader");
				return false;
			}
			if (!SignatureMatches(a_params, gsIn, "input") || !SignatureMatches(a_params, gsOut, "output")) {
				return false;
			}

			if (FAILED(a_dev->CreateGeometryShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, a_out.ReleaseAndGetAddressOf()))) {
				Log("  CreateGeometryShader failed");
				return false;
			}
			return true;
		}

		void Build(ID3D11Device* a_dev, const void* a_bytecode, std::size_t a_size, Entry& a_entry)
		{
			Log("GrassCollisionNG: preparing a geometry shader for a grass vertex shader (" + std::to_string(a_size) + " bytes)");

			std::vector<Param> outs;
			if (!ReadSignature(a_bytecode, a_size, false, outs) || outs.empty()) {
				Log("  could not read the vertex shader output signature");
				a_entry.failed = true;
				return;
			}

			std::string sig;
			for (const auto& p : outs) {
				sig += "  out " + p.name + std::to_string(p.index) + " reg " + std::to_string(p.reg) + " mask " + std::to_string(p.mask) + "\n";
			}
			Log(sig + "  (" + std::to_string(outs.size()) + " outputs)");

			bool hasPos = false;
			for (const auto& p : outs) {
				if (!ContiguousMask(p.mask)) {
					Log("  unsupported: non-contiguous component mask on " + p.name + std::to_string(p.index));
					a_entry.failed = true;
					return;
				}
				if (p.sv == D3D_NAME_POSITION) {
					hasPos = true;
				} else if (p.sv != D3D_NAME_UNDEFINED && p.sv != D3D_NAME_CLIP_DISTANCE && p.sv != D3D_NAME_CULL_DISTANCE) {
					Log("  unsupported: system value output " + p.name);
					a_entry.failed = true;
					return;
				}
			}
			if (!hasPos) {
				Log("  unsupported: no SV_Position output");
				a_entry.failed = true;
				return;
			}

			// Attempt 1: declare members ordered by register, then by first component, so the HLSL
			// compiler's packing reproduces the vertex shader's layout. Attempt 2: original order.
			std::vector<Param> byRegister = outs;
			std::stable_sort(byRegister.begin(), byRegister.end(), [](const Param& a, const Param& b) {
				if (a.reg != b.reg) {
					return a.reg < b.reg;
				}
				return std::countr_zero(static_cast<unsigned>(a.mask)) < std::countr_zero(static_cast<unsigned>(b.mask));
			});

			for (int attempt = 0; attempt < 2; ++attempt) {
				const auto& list = attempt == 0 ? byRegister : outs;
				std::size_t posIndex = 0;
				for (std::size_t i = 0; i < list.size(); ++i) {
					if (list[i].sv == D3D_NAME_POSITION) {
						posIndex = i;
						break;
					}
				}
				if (TryBuild(a_dev, list, posIndex, a_entry.gs)) {
					Log("  ok (attempt " + std::to_string(attempt + 1) + ")");
					return;
				}
			}
			Log("  giving up on this vertex shader; grass drawn with it will not react");
			a_entry.failed = true;
		}

		bool EnsureConstantBuffer(ID3D11Device* a_dev)
		{
			if (g_cb && g_cbDevice == a_dev) {
				return true;
			}
			g_cb.Reset();
			D3D11_BUFFER_DESC bd{};
			bd.ByteWidth = static_cast<UINT>(kCbSize);
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			if (FAILED(a_dev->CreateBuffer(&bd, nullptr, g_cb.GetAddressOf()))) {
				Log("GrassCollisionNG: could not create the constant buffer");
				return false;
			}
			g_cbDevice = a_dev;
			g_uploadedVersion = ~0ull;
			return true;
		}
	}

	void SetLogger(LogFn a_fn)
	{
		g_log = a_fn;
	}

	bool Bind(void* a_device, void* a_context, const void* a_vsBytecode, std::size_t a_vsSize, const FrameData& a_frame)
	{
		auto* dev = static_cast<ID3D11Device*>(a_device);
		auto* ctx = static_cast<ID3D11DeviceContext*>(a_context);
		if (!dev || !ctx || !a_vsBytecode || a_vsSize == 0) {
			return false;
		}

		auto& entry = g_cache[a_vsBytecode];
		if (entry.size != a_vsSize) {
			entry = Entry{};
			entry.size = a_vsSize;
			Build(dev, a_vsBytecode, a_vsSize, entry);
		}
		if (entry.failed || !entry.gs) {
			return false;
		}
		if (!EnsureConstantBuffer(dev)) {
			return false;
		}

		if (g_uploadedVersion != a_frame.version) {
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(ctx->Map(g_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
				return false;
			}
			std::memcpy(mapped.pData, &a_frame, kCbSize);
			ctx->Unmap(g_cb.Get(), 0);
			g_uploadedVersion = a_frame.version;
		}

		ID3D11Buffer* cb = g_cb.Get();
		ctx->GSSetShader(entry.gs.Get(), nullptr, 0);
		ctx->GSSetConstantBuffers(0, 1, &cb);
		g_bound = true;
		return true;
	}

	void Unbind(void* a_context)
	{
		if (!g_bound) {
			return;
		}
		if (auto* ctx = static_cast<ID3D11DeviceContext*>(a_context)) {
			ctx->GSSetShader(nullptr, nullptr, 0);
		}
		g_bound = false;
	}
}
