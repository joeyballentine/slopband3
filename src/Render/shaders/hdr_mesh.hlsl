// native_hdr: mesh.hlsl's PSMain into a floating point target, Direct3D 12
// only. tools/shaders/build_shaders.py compiles it into hdr_mesh_shaders.gen.h;
// rerun it after changing mesh.hlsl or a file it includes.
#include "hdr_model.hlsli"
#define HDR_TARGET
#include "mesh.hlsl"
