/* Tezhip's D3D12 sample gate: MiniEngine's converters of source assets (TextureConvert.cpp and MeshConvert.cpp, which
 * need DirectXTex and DirectXMesh). The assets it runs with are converted already, so these convert nothing. */
#include "ModelLoader.h"
#include "MeshConvert.h"
#include "TextureConvert.h"

void CompileTextureOnDemand(const std::wstring &, uint32_t) {}
bool ConvertToDDS(const std::wstring &, uint32_t) { return false; }
void OptimizeMesh(Renderer::Primitive &, const glTF::Primitive &, const Math::Matrix4 &) {
    std::fputs("tezhip-samples: MiniEngine's mesh converter is not built\n", stderr);
    std::abort();
}
