// Local release helper. Inputs come from the player's installation.
// The audit mode also exercises the exact mesh builder used by the game.
#include <windows.h>
#include <DirectXTex.h>
#include <cstdio>
#include "../../src/graphics/bsplib/cockpitmesh.h"

static int buildAtlas(const wchar_t *in, const wchar_t *out)
{
    using namespace DirectX;
    ScratchImage source, pixels, large, compressed;
    if (FAILED(LoadFromDDSFile(in, DDS_FLAGS_NONE, nullptr, source))) return 1;
    const auto &meta=source.GetMetadata();
    if (meta.width!=2048 || meta.height!=2048 || meta.format!=DXGI_FORMAT_BC1_UNORM ||
        meta.arraySize!=1 || meta.depth!=1) return 2;
    if (FAILED(Decompress(*source.GetImage(0,0,0),DXGI_FORMAT_R8G8B8A8_UNORM,pixels)) ||
        FAILED(Resize(*pixels.GetImage(0,0,0),4096,4096,
            TEX_FILTER_CUBIC | TEX_FILTER_FORCE_NON_WIC,large))) return 3;

    // Limit local contrast enhancement at label edges. Leave alpha and the outer
    // border alone. Keep the original in a separate buffer for symmetric taps.
    auto &image=*large.GetImage(0,0,0);
    CockpitMesh::Bytes copy(image.pixels,image.pixels+image.slicePitch);
    const ptrdiff_t stride=image.rowPitch;
    for (int y=1;y<4095;++y)
    for (int x=1;x<4095;++x)
    {
        const auto pos=y*stride+4*x;
        auto p=copy.data()+pos;
        // Subtle deterministic grain in mid-tones, below the level of the lettering.
        unsigned seed=(unsigned(x)*0x9e3779b1u) ^ (unsigned(y)*0x85ebca6bu);
        const int grain=p[1]>32 && p[1]<128 ? int((seed^(seed>>12))%5)-2 : 0;
        for (int c=0;c<3;++c)
        {
            int diff=4*p[c]-p[c-4]-p[c+4]-p[c-stride]-p[c+stride];
            int value=p[c]+(diff>80?10:diff< -80?-10:diff/8)+grain;
            image.pixels[pos+c]=uint8_t(value<0 ? 0 : value>255 ? 255 : value);
        }
    }
    if (FAILED(Compress(image,DXGI_FORMAT_BC1_UNORM,TEX_COMPRESS_DEFAULT,0.5f,compressed)))
        return 4;
    return FAILED(SaveToDDSFile(*compressed.GetImage(0,0,0),DDS_FLAGS_NONE,out)) ? 5 : 0;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc==4 && !wcscmp(argv[1],L"atlas")) return buildAtlas(argv[2],argv[3]);
    if (argc!=5 || wcscmp(argv[1],L"audit")) return 10;
    FILE *input=_wfopen(argv[2],L"rb");
    if (!input) return 11;
    CockpitMesh::Bytes data(2953752), result;
    size_t n=fread(data.data(),1,data.size(),input);
    fclose(input);
    if (!CockpitMesh::enhance(data.data(),n,_wtoi(argv[3])!=0,result)) return 12;
    FILE *output=_wfopen(argv[4],L"wb");
    if (!output) return 13;
    n=fwrite(result.data(),1,result.size(),output);
    fclose(output);
    return n==result.size() ? 0 : 14;
}
