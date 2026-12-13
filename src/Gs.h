#pragma once

// Direct3D 11 side of the mod. This file deliberately knows nothing about Skyrim.
//
// Idea: the game's own grass vertex shader stays untouched. Right after it, we insert a
// geometry shader that is generated on the fly to match that vertex shader's output exactly.
// It only changes the clip-space position of each vertex: it converts it back to world space,
// bends it away from nearby actors, and converts it back.

#include <cstddef>
#include <cstdint>

namespace Gs
{
	constexpr int kMaxActors = 16;

	struct FrameData
	{
		float vp[16];                  // world -> clip, row-major rows, column-vector convention
		float invVp[16];               // clip -> world
		float params0[4];              // x = actor count, y = blade height, z = push, w = flatten
		float params1[4];              // x = height exponent, y = max height above feet, z = max below feet
		float actors[kMaxActors][4];   // xyz = feet position, w = radius
		std::uint64_t version;         // bump whenever anything above changed (must stay last)
	};

	using LogFn = void (*)(const char*);

	void SetLogger(LogFn a_fn);

	// Binds a matching geometry shader for the vertex shader whose bytecode is given.
	// Returns false (and binds nothing) if that vertex shader can't be handled.
	// device = ID3D11Device*, context = ID3D11DeviceContext*
	bool Bind(void* a_device, void* a_context, const void* a_vsBytecode, std::size_t a_vsSize, const FrameData& a_frame);

	// Unbinds the geometry shader again. Cheap to call when nothing is bound.
	void Unbind(void* a_context);
}
