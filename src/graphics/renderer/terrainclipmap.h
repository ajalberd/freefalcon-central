// terrainclipmap.h -- Artscout - 2026: #78 mesh-shader terrain, data side.
// Streams the theater posts into a toroidal GPU clipmap (one array slice per
// LOD) and publishes the constants ffterrain.hlsl reads. No vertices.
#ifndef _TERRAINCLIPMAP_H_
#define _TERRAINCLIPMAP_H_

class RViewPoint;

#define TCLIP_MAX_LODS 8  // must match MAX_CLIP_LODS in ffterrain.hlsl
#define TCLIP_TEXELS 256  // posts per clipmap slice edge
#define TCLIP_CHUNK 8     // quads per chunk edge (CHUNK_QUADS in the shader)
#define TCLIP_TILES (TCLIP_TEXELS / TCLIP_CHUNK) // bounds tiles per slice edge

// One clipmap level, mirroring ClipLevel in ffterrain.hlsl field for field.
struct TerrainClipLevelGpu
{
    int originPost[4]; // xy = window origin (row,col) in level posts
    int ringOuter[4];  // rLo, rHi, cLo, cHi
    int ringInner[4];  // finer LOD's box; w < 0 = none
    int chunkSpan[4];  // x = first chunk id, y = per row, z = count, w = per col
};

// Mirrors cbTerrain. One cbuffer, one C++ mirror -- keep the order identical.
struct TerrainClipConstants
{
    // Per VIEW (flat = 1, stereo = 2, quad-views = 4), indexed by SV_ViewID.
    // The neutral code fills every slot with the base matrix; a backend that
    // draws view-instanced overwrites them per eye.
    float view[4][16];
    float proj[4][16];
    float camPos[4];
    float params[4];      // FeetPerPost, day/night, morph posts, clip texels
    unsigned int flags[4]; // TF_* bits, clip LOD count, base LOD, chunk count
    float fog[4];
    float fogColor[4];
    float sunDir[4];     // xyz = ray direction (away from the sun)
    float sunColor[4];   // rgb = sun diffuse
    float sunAmbient[4]; // rgb = scene ambient
    float misc[4];       // xy = screen size (px), z = time (sec)
    float frustum[6][4];
    TerrainClipLevelGpu clip[TCLIP_MAX_LODS];
    // Artscout - 2026: cumulus shadows (cloudshadow.h). Appended: MUST match
    // gCloudSh0/gCloudSh1/gCloudShSlot at the end of cbTerrain.
    float cloudSh0[4];            // xy = mask origin, z = cloud plane z, w = 1/size
    float cloudSh1[4];            // xyz = toward the sun, w = strength (0 = off)
    unsigned int cloudShSlot[4];  // x = the mask's bindless slot (~0 = none)
    // Artscout - 2026: world sun shadows. Appended: MUST match gWShadow* at the end of cbTerrain.
    float wShadowVP[16];          // row-vector: (world position - origin) -> shadow clip
    float wShadowParams[4];       // x = 1/res, y = bias (clip), z = strength, w = 1 when armed
    float wShadowOrigin[4];       // xyz = origin, world feet
    unsigned int wShadowSlot[4];  // x = the map's bindless slot (~0 = none)
    // Artscout - 2026: sunrise/sunset horizon glow for the fog: xyz = toward the sun, w = strength. MUST match gHorizonGlow.
    float horizonGlow[4];
    // Artscout - 2026: dynamic ground-combat flash/fire point lights for night & day terrain illumination.
    // MUST match gBattleLightCount / gBattleLightsPos / gBattleLightsCol at the end of cbTerrain.
    unsigned int battleLightCount[4]; // x = active count (0..16), yzw = pad
    float battleLightsPos[16][4];     // xyz = camera-relative world feet, w = radius (feet)
    float battleLightsCol[16][4];     // rgb = warm flash/fire tint, w = intensity
};

// Register a short-lived dynamic terrain point light (artillery flash, tank muzzle blast, burning wreck).
// World coordinates in feet (same frame as camPos/eyePos, Z down). Safe no-op if durationSec <= 0.
void TerrainClipmap_AddBattleLight(float wx, float wy, float wz,
                                   float radiusFt, float r, float g, float b,
                                   float intensity, float durationSec);

// Per-frame: stream in whatever the camera uncovered, rebuild the rings and the
// constants. False = nothing to draw this frame (no device support, no data yet).
// camPos = the VIEWPOINT position: the theater's block lists are centred on it,
// so it is what picks the posts and lays out the rings. eyePos = the position
// the scene's view matrix was actually built for (viewpoint + head/eye offset),
// and the only thing the vertices may be pre-translated by. The two differ by
// the head lean / 6DOF / turbulence offset. NULL eyePos reuses camPos.
bool TerrainClipmap_Update(RViewPoint* vp, const float camPos[3],
                           const float eyePos[3], float dayNight);

const TerrainClipConstants& TerrainClipmap_Constants();
int TerrainClipmap_ChunkCount();

// Drop every window (theater change / teleport): the next Update refills.
void TerrainClipmap_Invalidate();

#endif // _TERRAINCLIPMAP_H_
