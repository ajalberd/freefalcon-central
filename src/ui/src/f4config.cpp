////////////////////////////////////////////////
// Falcon4.cfg stuff

#include <ciso646>

#include <stdio.h>
#include <windows.h>
#include <algorithm> // Artscout - 2026: config\mods\*.cfg in name order
#include <string>
#include <vector>
#include "../../sim/include/phyconst.h" //JAM 19Sep03
#include "../../graphics/include/nearclip.h" // Artscout - 2026: g_fCpuNearClip lives in CpuNearClip()

// PHASE 1 D3D7->D3D11: when true DXContext::Init brings up D3D11Backend instead of DDraw7/D3D7.
// Artscout - 2026 (D3D11 purge C0): default OFF -- D3D12 is now the sole GPU backend. Nothing sets this
// true anymore, so the D3D11 render path in DXContext::Init is unreachable. The class/files are removed
// in later purge stages; this flag lingers only until the last g_bUseD3D11 gate is gone.
// Artscout - 2026: #DX12 Phase 1 -- when true DXContext::Init brings up D3D12Backend (and clears g_bUseD3D11
// so the D3D11 render path stays out). g_bUseD3D12 itself is DEFINED in d3d12backend.cpp. "UseD3D12".
extern bool g_bUseD3D12;

// VR: when true (and g_bUseD3D11) DXContext::Init also brings up OpenXRBackend over the
// D3D11 device. Default OFF -- the flat desktop path is the normal mode and stays available.
// Artscout - 2026: temporarily forced ON to bring up / test the OpenXR milestone-1 path.
bool g_bUseOpenXR = true;

// Artscout - 2026: "VR is actually presenting stereo to the HMD THIS frame" -- distinct from
// g_bUseOpenXR ("VR enabled in the options"). When VR is enabled in options but the headset is OFF
// (or the runtime says skip), BeginStereoFrame() returns < 1 and we render the FLAT desktop path; in
// that case this flag is FALSE. Set once per frame in the otwloop render (from xrN >= 1). All per-frame
// VR RENDERING branches (menu reposition, mouse-pick projection, ...) must gate on THIS, not on
// g_bUseOpenXR -- otherwise they corrupt the flat path whenever the headset is simply turned off.
bool g_bVrFrameActive = false;

// Artscout - 2026 (VR): when true AND the runtime exposes XR_VARJO_QUAD_VIEWS, bring the session up
// with the 4-view quad config (foveated: wide periphery + narrow focus per eye). EXPERIMENTAL --
// the engine renders each view with a symmetric projection + IPD offset (fine for stereo / fixed
// foveation), but gaze-tracked off-center focus views need asymmetric projection wiring first. Keep
// OFF by default so the proven 2-view stereo path stays the norm. Enable with FFViper.cfg "UseQuadViews 1".
bool g_bUseQuadViews = false;

// Artscout - 2026: #DX12 п.5 -- single-pass STEREO via D3D12 view instancing (SV_ViewID). When true AND the
// device exposes a ViewInstancing tier AND the DXC/SM6.1 VI shaders compile AND the session is 2-view STEREO
// (NOT quad), the whole GPU-matProj scene (terrain/objects/cockpit BSP/particles) is drawn ONCE and the
// rasterizer replicates each primitive to both eye RT-array slices -> ~halves the scene draw-call submission
// (the #65 CPU bottleneck). The screen-space 2D symbology (HUD/RTT displays/menu/cursor) still renders per
// eye in a thin tail. OFF by default so the proven per-eye loop stays the norm; any prerequisite failing
// falls back to it automatically. Enable with FFViper.cfg "VrViewInstancing 1". Needs dxcompiler.dll shipped.
bool g_bVrViewInstancing =
    true; // Artscout - 2026: default ON (confirmed working; falls back if SM6.1/DXC unavailable)
// Artscout - 2026 (#107 GROUPED Vulkan multiview): default OFF -- opt-in validation. When ON (and on the Vulkan backend
// in a stereo/quad XR frame) the VR frame renders as N/2 multiview passes (RenderVulkanVR) instead of the per-eye loop:
// half the world geometry submission. STAGE 1a draws WORLD ONLY (no cockpit/HUD/menu tail yet). Enable: "VrVulkanMultiview 1".
bool g_bVrVulkanMultiview = true; // default ON -- the user's canonical VR-Vulkan path
extern bool
    g_bVulkanProfile; // Artscout - 2026: #107 PERF profiler flag (defined in VulkanBackend.cpp), registered below
// Artscout - 2026: also defined in VulkanBackend.cpp -- the validation layers
// and the GPU-terrain gate, registered below so a .cfg can flip them.
extern bool g_bVulkanValidation, g_bVulkanSyncValidation, g_bVulkanTerrain;
// Artscout - 2026 (#107 D3D12 VI cockpit): default OFF -- opt-in validation. When ON (and D3D12 view instancing is
// active) the 3D cockpit BSP is drawn INSIDE the view-instanced world pass (RenderWorldViewInstanced) so it rides
// SV_ViewID per eye -- 2x->1x cockpit geometry, mirroring the Vulkan STAGE 1b. The per-eye tail then draws ONLY the
// RTT displays + 2D overlays. Verify in the headset (per-eye correctness). Enable: FFViper.cfg "VrD3D12ViCockpit 1".
bool g_bVrD3D12ViCockpit = true; // default ON
// Artscout - 2026 (#107): OpenXR TURBO MODE -- absorb the xrWaitFrame pacing block (~2.2ms/frame measured) on a
// background thread so the render thread never stalls on the compositor gate. Grows the per-frame work budget to
// the full HMD interval -> steadier locked-rate fps. Off by default; enable: FFViper.cfg "set g_bXrTurboMode 1".
bool g_bXrTurboMode = false;
// #59 subtitle quad position (head-locked, metres at 1.4m plane). Defaults per Albert: from the original top spot
// (y 0.64) moved DOWN ~a third of the view and RIGHT ~a sixth.
// #107 PERF spike fix: terrain tile textures used to be created+uploaded SYNCHRONOUSLY on the render thread the
// first frame a freshly-streamed tile became visible (GetTileSRV -> Activate) -- a streaming burst activated dozens
// at once = the 17-67ms TerrAcc spikes ([VKPROF-WORST]) and the multi-second entry hang. Budget: at most N Activates
// per terrain render; the rest fall back to an already-loaded res / the far texture / flat colour (all existing
// fallbacks) and pop in over the next frames. <=0 = unlimited (old behaviour).
int g_nTileActivatePerFrame = 16;
int g_nTileActivateBudget = 0; // live countdown, reset by TerrainGpu_Render
float g_fVrSubQuadX = 0.35f;
float g_fVrSubQuadY = 0.25f;
// Artscout - 2026: measure the eye offset along the HEAD's right axis instead of the raw appSpace X (which decays as
// cos(yaw) and flips sign past 90 degrees). Off = the shipped appSpace-X behaviour.
bool g_bVrEyeLatHeadFrame = false;
// Artscout - 2026: render/submit STEREO views with the runtime's true off-axis fov (as quad-views already does). A
// Quest 3 eye is 7 degrees off-axis, mirrored -- a symmetric pair splits by 14 and never fuses. 0 = old symmetric.
bool g_bVrStereoOffAxis = true;
// Artscout - 2026: put the eyes' SHARED vertical off-axis into the base (CPU sky / 2D-screen) projection under stereo
// off-axis. 0 = base stays symmetric -- use it if the HUD/RTT symbology sits vertically off.
bool g_bVrStereoSkyOffAxis = true;
// Apply the per-eye IPD along the HEAD's right axis rather than the airframe's. The eyes are separated across the
// skull, so that separation rotates with the head; the old path added it to body-right and rotated by ownshipRot
// (the JET's orientation, which holds no head rotation), so it was only correct looking straight ahead and drifted
// as the head turned. Companion to VrEyeLatHeadFrame: that one fixes the MAGNITUDE, this one the AXIS. 0 = legacy.
bool g_bVrHeadRelIpd = true;
// Same fix applied to the VR mouse cursor's per-eye stereo offset, which also lived on the airframe's right axis
// (measured ~634px of eye-to-eye cursor split aiming at the lower-left panel vs ~226px near centre). 0 = legacy.
bool g_bVrHeadRelCursorIpd = true;
// And the same for the RTT display panels' per-eye offset, which went onto Pan.y (body right). This one is driven by
// g_fVrDisplayIpd on its own code path, so neither VrHeadRelIpd nor VrViewInstIpdSign affects it -- it shows up as the
// MFDs/aux consoles going cross-eyed as the head turns while the rest of the pit converges. 0 = legacy body axis.
bool g_bVrHeadRelDisplayIpd = true;
// Vulkan multiview only: rotate the per-view IPD (worldOffs) by cameraRot rather than ownshipRot. Unlike the per-eye
// path, one worldOffs serves both the stage-1 world/cockpit and the stage-2 RTT tail, so this is a genuine trade --
// on = correct convergence as the head turns; off = the flat-canvas RTT panel error stays head-independent. Default
// off, i.e. the shipped behaviour. Has no effect on D3D12 or the per-eye path.
bool g_bVrVulkanHeadRelIpd = false;
// IPD sign for the per-eye view matrices built for the VI pass (headset-tuned: flip to -1 if the eyes swap).
float g_fVrViewInstIpdSign = 1.0f;
// #DX12 п.5: intermediate VR sky fix under VI -- give the QUAD FOCUS group its off-axis for the 2D-screen sky so it
// matches the periphery (fixes "focus sky contrast/wander"). Periphery stays symmetric. Off if it misbehaves.
bool g_bVrPerEyeSky = true;
// #96: 3D world-space skydome (gradient dome + sun/moon world billboards, VI-correct per slice) replacing the 2D
// screen-space sky. OFF by default (legacy 2D path ships until confirmed in-headset). Tunables: dome radius (ft),
// sun/moon angular size as a fraction of the radius (so tan(halfAngle) ~ size).
// Artscout - 2026: D3D12 VALIDATION LAYER in any build (Release included). `set g_bD3D12Debug 1` + restart ->
// the layer is armed and every ERROR/CORRUPTION/WARNING is drained into the D3D12 log once per Present (deduped).
// Costs frame time -- diagnostics only, never for normal play. Needs the Windows "Graphics Tools" feature.
bool g_bD3D12Debug = false;
bool g_b3DSky =
    true; // Artscout - 2026: #96 default ON (3D skydome + stars/moon; confirmed)
// #21+: Instant Action starting/held fuel (lbs) for the OWNSHIP. Fuel is frozen (NoFuelBurn) in IA, so a lower value
// = lighter jet = better maneuverability (fuel never runs out anyway). 0 = don't override (full internal ~7200).
float g_fInstantActionFuel = 2000.0f;
// #96 sun disc warmth: blends the disc from untouched white (0) to the LEGACY sun's own tint (1 = default),
// which is 8-bit (252,250,223) taken from the pre-skydome DrawSun -- a mild warm white, tuned against
// SUN.DDS, which is already yellow. Atmospheric extinction multiplies on top at any setting and is 1,1,1
// at high sun, so the default reproduces the legacy sun exactly and still reddens the disc at sunset.
float g_fSunWarmth = 1.0f;
float g_fSkyDomeRadius = 200000.0f; // Artscout - 2026: #96 skydome radius (ft)
// #96: sun sprite HALF-size as a fraction of the dome radius. NOTE the sun is NOT like the moon: SUN.DDS has its
// halo BAKED IN -- the full-luminance disc is only the central ~28% of the sprite (measured: core out to ~36px of
// the 128px half-width, light gone by ~96px). So the sprite is NOT the disc. At the old 0.030 the sprite spanned
// 3.44deg and the visible DISC was 0.97deg -- 1.8x the real Sun. 0.01644 puts the disc at the true 0.53deg (the
// Sun and Moon are nearly the same angular size -- that is why total eclipses work), with the baked halo fading
// out by ~1.4deg and the wide additive glare (SUN_GLARE_HALF) on top of that.
float g_fSkyDomeSunSize = 0.01644f;
// #96: moon HALF-size as a fraction of the dome radius, so the angular DIAMETER = 2*this radians. 0.00455 = 0.52deg
// = the real Moon. The old 0.018 was 2.06deg -- FOUR times life-size, which is why it read as "too close": angular
// size is the brain's main distance cue for a body whose real size it knows. (Stereo is not involved: the dome sits
// at 200000ft, so the eye-to-eye parallax is ~1e-6 rad -- already at infinity.)
float g_fSkyDomeMoonSize = 0.00455f;
float g_fSkyDomeStarSize =
    0.0011f; // #96: star quad half-size (fraction of radius). Runtime knob `set g_fSkyDomeStarSize`.
float g_fSkyMapRotate =
    0.0f; // #96: equirect starmap azimuth rotation (0..1 = full turn). `set g_fSkyMapRotate`.
float g_fSkyMapBright =
    0.85f; // #96: starmap brightness multiplier. `set g_fSkyMapBright`.
float g_fSkyMapTilt =
    0.0f; // #96: starmap tilt OFFSET (turns) on top of the auto latitude tilt. `set g_fSkyMapTilt`.

// Artscout - 2026: graphics options driven by the Graphics/Advanced setup pages (persisted in
// DisplayOptions XML, synced into these engine globals at startup in winmain after LoadOptions, and on
// Apply). The engine reads these globals at the point of use; DisplayOptions is the UI source of truth.
bool g_bMsaaEnable = true; // 3D-scene + RTT multisample AA on/off
int g_nMsaaSamples =
    4; // requested MSAA sample count 1..8 (backend snaps to a supported level)
// Artscout - 2026: anisotropic texture filtering (world/terrain WRAP samplers, both backends, flat + VR). Read
// at sampler creation -> applied on entering 3D (like MSAA/resolution). OFF -> plain trilinear (linear mip).
bool g_bAnisoEnable = true; // anisotropic filtering on/off
// Artscout - 2026: textures reached by index from one resident heap instead of a bind per draw. Needs SM 6.6
// (D3D12) or descriptor indexing (Vulkan); falls back to the per-texture path when the device cannot do it.
bool g_bEnableBindless = true;
int g_nAnisoSamples =
    16; // max anisotropy 1..16 (1/off falls back to trilinear); clamped to a power of two
int g_nVrResolutionScale =
    100; // per-eye OpenXR swapchain resolution scale, percent 50..100

// Artscout - 2026 (#59 VR menu): head-locked in-3D comms/exit menu quad geometry (meters). The menu is drawn
// into a backend RGBA8 texture and composited as an XrCompositionLayerQuad in VIEW space -> always in front of
// the head, independent of quad-views/gaze (fixes "menu shows up in the periphery away from where you look").
// Distance forward (-Z) and panel height; width = height * aspect. Tune in-headset via FFViper.cfg.
float g_fVrMenuDist = 1.8f;
float g_fVrMenuHeight =
    1.82f; // #59: was 1.4 -- user asked the AWACS/comms in-scene menu ~1.3x bigger

// Artscout - 2026 (VR): per-eye IPD applied to the RTT display camera (HUD/MFD/DED/RWR panels) so they
// CONVERGE at the panel depth instead of diverging per eye. The world camera gets IPD via headOrigin;
// the displays use Pan = headPan*RTT_POSITION_SCALING (no IPD), so add it here. Units = display-space
// per foot (RTT_POSITION_SCALING=10.35); sign/magnitude headset-tunable via FFViper.cfg "VrDisplayIpd".
float g_fVrDisplayIpd =
    10.65f; // Artscout - 2026: RTT display IPD; headset-tuned (was 10.35 = RTT_POSITION_SCALING)
// (symbology sits ON the panel depth). Tune in-headset if needed (10.0-10.65).

// Artscout - 2026 (VR #61): draw the RTT display quads in the REAL cockpit-world frame (same transform
// as the BSP panels: world = ownshipRot * (canvas / RTT_POSITION_SCALING), camera = headOrigin) instead
// of the legacy Pan=headPan*10.35 "trick space". The trick space coincides on-screen in mono but is a
// different 3D space, so the per-eye stereo depth differs -> symbology floats in front of the panel and
// no single g_fVrDisplayIpd fixes both convergence AND depth. EXPERIMENTAL; FFViper.cfg "VrRttWorldCam 1".
bool g_bVrRttWorldCam = false;
// Artscout - 2026 (VR DX12 quad MFD drift): disarm the eye off-axis frustum-cant for the RTT display composite

// Artscout - 2026 (horizon): how far DOWN to extend the sky filler band past the terrain end (multiple
// of the filler height), to cover the near/far (fartiles) terrain seam with ground haze instead of a
// black gap. Bigger = covers more of the distant terrain with haze. FFViper.cfg "HorizonFillerExtend".
float g_fHorizonFillerExtend =
    8.0f; // Artscout - 2026: tuned (was 4.0); NOTE affects flat sky too (otwsky.cpp), not VR-only

// Artscout - 2026 (VR mouse): magnetic snap-radius multiplier for the 3D clickable cockpit in VR. The
// stock per-button hit radius (~6-24 px in DispWidth space) is far too tight to aim by hand through the
// headset, so the cursor never snaps/turns green and clicks miss. Multiplies td in the hover/anchor/
// click hit-tests (VR only; flat path untouched). FFViper.cfg "VrCursorMagnet". Tune up if snap is weak.
float g_fVrCursorMagnet =
    1.0f; // Artscout - 2026: headset-confirmed (was 6); stereo uses g_fVrCursorMagnetStereo

// Artscout - 2026 (VR mouse): per-axis sign/scale for undoing the view's off-axis when un-projecting the
// mouse ray (UnTransformPoint), so the focus cursor lines up with the periphery cursor. Separate X/Y
// because the viewport Y-flip / Flip permutation can invert the vertical sign independently of the
// horizontal. 0 = ignore that axis' off-axis; dial each until aligned. FFViper.cfg "VrCursorOffAxisX/Y".
float g_fVrCursorOffAxisX = -1.0f;
float g_fVrCursorOffAxisY = -1.0f;

// Artscout - 2026 (VR mouse): constant DISPLAY-pixel bias added to the projected button position in the
// clickable-cockpit hit-test. The big sideways shift (left-eye stereo off-axis ~330px) is handled by
// SetVRFrustum; this zeroes the small residual (~40px) -- the left-eye IPD camera-position parallax that
// TransformCameraCentricPoint drops, or a tiny CPU-fold/GPU off-axis mismatch. Dial X until the cursor
// snaps the button it visually sits on (positive = shift detection right). FFViper.cfg "VrDetectBiasX/Y".
float g_fVrDetectBiasX = 0.0f;
float g_fVrDetectBiasY = 0.0f;

// Artscout - 2026 (VR mouse): scale for the per-eye IPD parallax added to the projected button position.
// The left-eye camera is physically shifted sideways by half the IPD; the cockpit renders with that
// parallax but TransformCameraCentricPoint drops the camera position, so the buttons miss it. Because the
// miss is a 3D lateral offset divided by the button's depth, it is DIRECTION-dependent (drifts as the head
// turns) -- a constant DetectBias can't fix near and far panels at once (ICP wanted +100px while the MFD
// overshot). This adds the real IPD offset (feet*B3D scaling) so the correction scales with depth. 1.0 =
// geometric (+1). Confirmed in-headset: with DetectBias=0 the +1 IPD term lines ICP and the MFD up at the
// same time (the earlier "+1 slides right" was a leftover DetectBias=100 in the cfg, not the sign). Flip
// only if a future runtime reports the lateral offset with the opposite body-right sign. FFViper.cfg "VrCursorIpd".
float g_fVrCursorIpd = 1.0f;

// Artscout - 2026 (VR controllers): laser-pointer clickable cockpit. The active hand's aim ray picks the
// nearest 3D button; trigger = click, thumbstick = 2-way switch/knob, A = zoom, B = recenter. Falls back to
// the VR mouse when no controller is tracked. All tunable in FFViper.cfg (calibrate in-headset).
bool g_bVrControllers = true; // master on/off. FFViper.cfg "VrControllers".
float g_fVrRayRadius =
    2.0f; // hit radius = button.dist * this (button units). FFViper.cfg "VrRayRadius".
float g_fVrRayReach =
    814.0f; // free-cursor reach along the ray when nothing is hit (button units). "VrRayReach".
// 814 = the F-16 panel plane at the default seat position. This is the depth the free-aim cursor sits at with
// nothing under it, so it wants to be ON the panel: at the previous 300 the cursor floated well in front of the
// pit, carrying stereo disparity for a depth nothing occupies, and visibly split in two. It also re-centres the
// dPt acceptance window in VCock_Exec ([0.6x, 1.6x] = [488, 1302], which brackets the panel; [180, 480] did not).
// Controller users who want a shorter free ray can set it back in FFViper.cfg.
// Artscout - 2026 (#58 true 3D mouse): sign/scale of the mouse ray's horizontal/vertical NDC->frustum-tangent
// mapping. 1 = direct; -1 flips that axis if the cursor moves mirrored in-headset. Tune in FFViper.cfg then bake.
float g_fVrMouseRayX = 1.0f;
float g_fVrMouseRayY = 1.0f;
// Artscout - 2026 (#58 true 3D mouse): hit radius = button.dist * this, for the MOUSE ray only (separate from the
// controller's VrRayRadius -- the eye-origin mouse aims coarser than the near hand). Headset-tuned; FFViper.cfg.
float g_fVrMouseRayRadius = 2.0f;
float g_fVrThumbThresh =
    0.6f; // thumbstick deflection that counts as a press. "VrThumbThresh".
float g_fVrKnobRepeatMs =
    160.0f; // held-thumbstick repeat interval for knobs/switches (ms). "VrKnobRepeat".
float g_fVrRayOriginOfs =
    0.0f; // calibration: shift the ray origin forward along its dir (button units). "VrRayOriginOfs".
// Artscout - 2026 (VR): fine-align the visible/pick ray. The ray now leaves the index FINGERTIP directly (same
// transform as the drawn mesh -- VrIndexTip/Dir), so these are just fine-tune: pitch/yaw (deg) tilt the direction,
// up/right/ofs (button units) nudge the ORIGIN. DEFAULT 0 (ray already on the finger). "VrRayPitch/Yaw/OriginUp/Right".
float g_fVrRayPitch = 0.0f;
float g_fVrRayYaw = 0.0f;
float g_fVrRayOriginUp = 0.0f;
float g_fVrRayOriginRight = 0.0f;
bool g_bVrRayFlipH =
    true; // flip the ray's right axis (horizontal). The axis fix is a 180deg turn that
// inverts left/right; this un-inverts it. Toggle in-headset. "VrRayFlipH".
bool g_bVrRayFlipV =
    false; // flip the ray's vertical axis if up/down comes out inverted. "VrRayFlipV".
float g_fVrRayIpd =
    1.0f; // stereo disparity scale for the beam/cross (per-eye IPD shift). Negative
// flips the eye sign; 0 = flat/mono. Tune so the cross sits AT the switch. "VrRayIpd".
// Artscout - 2026 (VR controller model): draw the real controller mesh (Index/Oculus render model, OBJ under
// art\ckptart\controllers\) instead of the wireframe when a controller is tracked. "VrControllerModel".
bool g_bVrControllerModel = true;
// Artscout - 2026 (VR): draw HAND meshes (art\ckptart\controllers\glove_left/right.obj) instead of the
// controller model. Ready for when the trimmed/split glove OBJs are dropped in -- no rebuild to switch. "VrUseHands".
bool g_bVrUseHands = true;
// Artscout - 2026: collapse multi-position rotary switches (MasterArm, RF, MainPower, INS, HUD scales, ...) to
// ONE hotspot at their centroid and cycle through positions (LMB/thumb-up = next, RMB/thumb-down = prev). Set 0
// to keep each position as its own clickable spot (old behaviour). "VrSwitchGroups". Restart to apply, no rebuild.
bool g_bVrSwitchGroups = true;
bool g_bEnhancedCockpit = false;
bool g_bCockpitGeometry = true;
bool g_bCockpitAtlasHD = false;
float g_fVrModelScale =
    0.7f; // controller-mesh size multiplier (metres->cockpit). Default from glove-hand calibration. "VrModelScale".
// Artscout - 2026 (VR controller model): runtime orientation of the mesh in its own local frame (degrees), so
// any model (controller/hands) can be aligned to the grip pose WITHOUT a rebuild. "VrModelYaw/Pitch/Roll".
float g_fVrModelYaw = 0.0f;
float g_fVrModelPitch = 0.0f;
float g_fVrModelRoll =
    5.0f; // glove-hand calibration default; retune per controller in cfg.
// Artscout - 2026 (VR model look): draw the hand/controller mesh OPAQUE (solid) instead of alpha-blended
// (see-through). "VrModelOpaque". Cull mode for the single-sided mesh: 0=none (may double), 1=back, 2=front
// -- flip 1<->2 if the solid hand looks inside-out. "VrModelCull". Both apply live (no rebuild).
bool g_bVrModelOpaque = true;
float g_fVrModelCull = 1.0f;
// Artscout - 2026 (#11): draw the 26-joint finger-tracking SKELETON overlay (XR_EXT_hand_tracking wireframe bones)
// on top of the solid hand/controller mesh. OFF by default -- with controllers the solid textured hands are what you
// want; the skeleton is redundant clutter ("finger tracking нафиг не сдался"). "VrHandSkeleton". Live, no rebuild.
bool g_bVrHandSkeleton = false;
// Artscout - 2026 (#11): ENABLE the runtime controller render-model OpenXR extensions (MSFT_controller_model /
// EXT_render_model / EXT_interaction_render_model + their EXT_uuid dependency). OFF by default -- we draw our OWN
// hand/controller OBJ meshes, so the runtime glTF models are unused and only risk xrCreateInstance dependency
// failures on some runtimes. "VrControllerRenderModels". Restart to apply (instance-creation time).
bool g_bVrControllerRenderModels = false;

// Artscout - 2026 (VR hands): pointing gesture. Squeeze grip -> hand curls to a fist with the index extended
// and the laser turns on (from the fingertip). g_nVrRayToggle: -1 auto (Touch=hold, Index/Knuckles=toggle
// because the capacitive force grip is tiring to hold), 0 always hold, 1 always toggle. "VrRayToggle".
int g_nVrRayToggle = -1;
float g_fVrGripThresh =
    0.5f; // squeeze value above which the grip counts as engaged. "VrGripThresh".
float g_fVrClenchSpeed =
    6.0f; // clench morph speed (units/sec; ~0.17s to full fist). "VrClenchSpeed".
// Index fingertip point + "continue-the-finger" direction in model-local metres (RIGHT hand; left mirrors X),
// from the offline baker. The laser leaves this point along this direction. Retune only if the mesh changes.
// "VrIndexTipX/Y/Z", "VrIndexDirX/Y/Z".
float g_fVrIndexTipX = 0.0226f;
float g_fVrIndexTipY = -0.2301f;
float g_fVrIndexTipZ = 0.0537f;
float g_fVrIndexDirX = 0.297f;
float g_fVrIndexDirY = -0.952f;
float g_fVrIndexDirZ = 0.078f;

// Artscout - 2026 (#58 VR mouse): SEPARATE clickable-cockpit calibration for PLAIN STEREO (no quad-views).
// The quad-views constants above were tuned against the FOCUS view's narrow gaze FOV; plain stereo projects
// the cockpit through the full ~100deg eye FOV, so the projected-button residual + snap radius differ and the
// cursor misses. These *Stereo variants are used only when g_bUseQuadViews is OFF (xrStereo). Defaults equal
// the quad values -- dial them in plain stereo without disturbing the quad calibration. FFViper.cfg
// "VrCursorMagnetStereo" / "VrDetectBiasXStereo" / "VrDetectBiasYStereo" / "VrCursorIpdStereo".
float g_fVrCursorMagnetStereo =
    1.0f; // Artscout - 2026 (#58): stereo's full FOV packs buttons denser than quad's zoom focus -> ~1, not quad's 6
float g_fVrDetectBiasXStereo =
    -245.0f; // Artscout - 2026 (#58): tuned in-headset for plain stereo (detect was ~2/3 MFD right of the button)
float g_fVrDetectBiasXStereoDx12 =
    -180.0f; // Artscout - 2026 (VR DX12): D3D12 stereo cursor maps ~65px differently -> its own detect bias (tuned in-headset). Used on the D3D12 path; D3D11 uses g_fVrDetectBiasXStereo.
float g_fVrDetectBiasYStereo = 0.0f;
float g_fVrCursorIpdStereo = 1.0f;

// Artscout - 2026 (HUD): display-scale for the bore/override 262mr ASEC circle. Our 3D HUD glass FOV
// is small (~7.8deg half), so the true-angular 262mr ASEC (R~0.96 units) nearly fills the HUD and
// overlaps the (inward-compressed) airspeed/altitude tapes (~0.64). Scale the DISPLAYED circle to sit
// inside the tapes -- consistent with the compressed symbology. 1.0 = true size. FFViper.cfg "AsecScale".
// 1.0 = TRUE 262mr angular size (R~0.9). The circle SITS OUTSIDE the airspeed/altitude tapes -- correct,
// like the real F-16 / BMS ASEC bore reticle (the tapes are meant to be inside the circle). Live: set
// AsecScale (only shrink if a specific HUD FOV needs it). The reference's fixed 0.6 reticle was too small.
float g_fAsecScale =
    0.85f; // Artscout - 2026: headset-tuned (was 1.0); NOTE affects flat HUD too (mislhud.cpp), not VR-only

// Artscout - 2026 (HUD): scale the 3D HUD glass canvas (combiner) around its center -> widens the HUD
// FOV. Our glass is small (~7.8deg half) so true-angular symbology (262mr ASEC) overflows and the
// tapes cram inward. Widening makes the existing symbology fall into correct F-16 angles AND keeps the
// FPM/pitch-ladder world-aligned (the HUD half-angle is derived from this canvas). 1.0 = stock glass.
// Tune via FFViper.cfg "HudCanvasScale" using the desktop mirror; if symbology spills past the combiner
// frame, the frame (cockpit model) is the limit. ~1.3-1.6 ≈ a 20-25deg F-16 HUD.
float g_fHudCanvasScale =
    0.9f; // Artscout - 2026: headset-confirmed -- with the stencil aperture clip (Hud3DGlassClip)
// the HUD no longer needs shrinking to fit, so 0.9 (true-ish FOV) + AsecScale 1.0 are kept
// and the clip handles the frame. Tune live: set HudCanvasScale / set AsecScale.

// Artscout - 2026 (VR screenshots): take a screenshot from the rendered EYE rather than the desktop
// back buffer. In a VR session the eyes go straight to the compositor's own swapchains and nothing
// writes the desktop back buffer beyond its clear, so the screenshot key used to save a pure black
// 1920x1080 BMP every time. With this on, EndEyeFrame claims a pending request and reads the left
// eye image (full eye resolution) while it is still acquired; the desktop path stands aside for a
// few frames and takes over if no eye claims it, which keeps the key working in the head-locked
// menu. Off = the old desktop-back-buffer behaviour. FFViper.cfg "set g_bXrMirror 0/1".
//
// NOTE: this flag previously described a desktop mirror blit that was never implemented -- it was
// declared, defaulted true, registered here, and read by nothing at all, while the capture path in
// d3d12backend.cpp was written against the assumption that it worked.
bool g_bXrMirror = true;

// Artscout - 2026 (VR quad-views): sign/scale for the off-axis (asymmetric) per-view frustum
// (Render3D::SetVRFrustum). 1.0 = on, -1.0 = flip that axis, 0.0 = disable. Headset-confirmed:
// X=+1 (periphery composites), Y=-1 (else the focus ground inverts vertically). Tunable via FFViper.cfg.
float g_fQuadOffAxisX = 1.0f;
float g_fQuadOffAxisY = -1.0f;

template <class T> class ConfigOption
{
public:
    char *Name;
    T *Value;

    bool CheckID(char *str)
    {
        return stricmp(&str[3], Name) == 0;
    }
};

extern char FalconDataDirectory[];
extern "C" int g_nBWMaxDeltaTime; // needed to link into C files (capi.c)
// Artscout - 2026: JHMCS helmet-mounted cueing, defined in sim/otwdrive/hmcs.cpp (knobs described in hmcs.h).
extern int g_nHmcs, g_nHmcsLevel;
extern bool g_bHmcsSlaveSeeker, g_bHmcsSlaveRadar, g_bHmcsHudBlank, g_bHmcsLog;
extern float g_fHmcsHudHalfWidth, g_fHmcsHudTop, g_fHmcsHudBottom, g_fHmcsScale, g_fHmcsTextScale;
extern bool g_bHudStrokeFont; // Artscout - 2026: render2d.cpp
extern float g_fHudFontScale;
extern bool g_bHudFlirDebug; // Artscout - 2026: vcock.cpp, raw HUD FLIR target overlay
extern int g_nHudFlirRes; // Artscout - 2026: vcock.cpp, HUD FLIR render target size
extern float g_fHudGainNight; // Artscout - 2026: vcock.cpp, HUD gain at the top of the SYM wheel at night
extern float g_fHudGainMin, g_fHudGainMax; // Artscout - 2026: display.cpp, HUD SYM-wheel gain
extern bool g_bHudWheelStartMax; // Artscout - 2026: cpmanager.cpp
extern bool g_bHudTextTrace; // Artscout - 2026: display.cpp, diagnostic
extern "C" int g_nBWCheckDeltaTime;

// #define OPENEYES //; disabled until futher
//bool g_bEnableCATIIIExtension = false; //MI replaced with g_bRealisticAvionics
bool g_bWakeTurbulence = true;
bool g_bDrawWakeTurbulence = false;
bool g_bWeaponLaunchUsesDrawPointerPos =
    false; // MLR 2/19/2004 - when weapons are launched, they are launched for
// where thier 3d graphics were positioned, this will allow the F-111's
// weapons to be launched from the right spot ** DOESN'T WORK

bool g_bExtViewOnGround = false; // RAS -5Dec04- allow ext view if on ground
bool g_bForceDXMultiThreadedCoopLevel = true; // JB 010401 Safer according to e
int g_nThrottleMode = 0;
bool g_bEnableABRelocation = false;
bool g_bEnableWeatherExtensions = true;
bool g_bEnableWindsAloft = false;
bool g_bEnableColorMfd = true;
bool g_bEPAFRadarCues = false;
bool g_bRadarJamChevrons = false;
bool g_bAWACSSupport = false;
bool g_bAWACSRequired = false;
bool g_bAWACSBackground = false;
bool g_bMLU = false;
bool g_bServer = false;
bool g_bServerHostAll = false;
bool g_bLogEvents = false;
bool g_bVoiceCom = true;
bool g_bwoeir = false;
// Artscout - 2026 (3D kneeboard): which bitmap font the board on the knee draws its text pages with.
// The 2D board uses the cockpit dat's "kneefont", which is 0 = 6x4font.gif -- the smallest of the three,
// fine on a 345x500 panel you are looking straight at, small in a headset on a 5.6 in page seen at an
// angle. 2 = 10x7font.gif is the largest of the matched set (3 is warn_font, a different typeface, not a
// fourth size). -1 follows the 2D board. Glyphs scale with g_rttSS like everything else in the RTT pass,
// so this changes apparent SIZE, not sharpness -- the source bitmap is the resolution ceiling.
int g_nKnee3DFont = 2;
// Artscout - 2026 (NAVAIDS page): -1 picks the largest of the three sizes whose
// row still fits the page, which is what you want; 0/1/2 force one.
int g_nKneeNavaidFont = -1;
// Artscout - 2026 (FRONTS): weather that varies across the theater -- moving
// fronts, storm cells and clearings over drifting random patches, on top of the
// condition picked in Setup. 0 = the old single condition for the whole map.
int g_nWeatherFronts = 1;
// Campaign grid<->sim position fix (camplib/find.cpp SimToGrid). 1 = cell = floor(sim / size).
// 0 = the old round-to-nearest, under which 553 of 1024 grid coordinates read back one cell too
// high and a ground unit could never step onto one of them in a decreasing direction.
int g_nSimToGridFix = 1;
int g_nNavalAI = 1; // campaign: 1 = ships sortie, patrol over water and sail port to port, 0 = old (idle in port, 20 km north and back)
int g_nNavalTankerFuel = 50; // campaign: fuel one docked sea tanker adds to its team pool, scaled by missing refinery output (0 = off)
int g_nGtmReservesPerCycle = 8; // campaign: ground units the GTM may move up from reserve per tasking cycle (stock 1)
int g_nGtmKeepCaptureStall = 6; // campaign: with GtmKeepCapture, hours a kept attacker may sit without moving 1 km before it is re-tasked (0 = never)
int g_nGtmCaptureUnits = 3; // campaign: battalions the GTM may send at one capture objective per cycle (stock 1)
int g_nBattalionReinforceFix = 1; // campaign: 1 = keep a loaded battalion's reinforcement hour, 0 = old (all arrive at once)
// New fronts per campaign day, on average. 0 = only the ones already there.
float g_fWeatherFrontsPerDay = 3.0f;
// How much the random patches vary the condition: 0 none, 1 about a third
// of the map a step away from prevailing.
float g_fWeatherNoise = 0.8f;
// Artscout - 2026 (RWR): which bitmap font the RWR scope draws its symbols with. -1 (default) = the
// MFD font, which is what the scope has always used. 0/1/2 force one of the three matched sizes and 3
// is warn_font, a different typeface (bold, caps and digits only) rather than a fourth size. The font
// set is resolution-relative under g_bAutoScaleFonts -- at 1920 the three are 10x7, 12x9 and 16x12 --
// so a given number is not a given size. BMS draws its RWR with its rwr_font, which is the 10x7
// bitmap byte for byte, so 0 is the BMS size at widescreen resolutions.
int g_nRwrFont = -1;
// Artscout - 2026: extra muffling applied to sounds from outside the jet when the canopy is shut,
// on top of the aircraft's own sndExternalVol (every shipped aircraft uses -2000). Same units as
// the sound setup's "external attenuation" slider, so -1000 is about 10 dB more than the canopy
// used to add. It scales with how far the canopy is closed, and 0 turns it off.
int g_nCanopyAttenuation = -600;
// Artscout - 2026: size of the radio/comms (AWACS/Tower/wingman) popup menu, on a flat screen. VR
// uses its own g_fVrMenuScale. The menu's font is already the largest the pit data can name (index 2
// of the three matched sizes), so the box and the glyphs are scaled together rather than the font
// being stepped up. 1.0 = the stock size.
float g_fMenuScale = 1.4f;
// Artscout - 2026: level of the second internal engine layer (the rumble -- EngRumbleInt.wav, wired
// up in readin.cpp). It is authored about 20 dB hotter than the main internal loop, which is what a
// low-frequency layer needs to be felt and is the same relationship BMS uses for its own. This
// scales its rpm curve: 1.0 is the authored balance, 0 is off, 0.5 is half.
float g_fEngineRumbleLevel = 1.0f;
int g_nPadlockBoxSize = 2;
int g_nDeagTimer = 0;
int g_nReagTimer = 0;
bool g_bShowFlaps = false;
bool g_bLowBwVoice = false;
float clientbwforupdatesmodifyer = 0.7f;
float hostbwforupdatesmodifyer = 0.7f;
int g_nMaxUIRefresh =
    16; // 2002-02-23 S.G. To limit the UI refresh rate to prevent from running out of resources because it can't keep up with the icons (ie planes) to display on the map.
int g_nUnidentifiedInUI =
    1; // 2002-02-24 S.G. To limit the UI refresh rate to prevent from running out of resources because it can't keep up with the icons (ie planes) to display on the map.
float g_fIdentFactor =
    0.75f; // 2002-03-07 S.G. So identification is not at full detect range but a factor of it
bool g_bLimit2DRadarFight =
    true; // 2002-03-07 S.G. So 2D fights are limited in min altitude and range like their 3D counterpart
bool g_bAdvancedGroundChooseWeapon =
    true; // 2002-03-08 S.G. So 3D ground vehicle choose the best weapon based target min/max altitude and min/max range while the original code was just range (max range, not min range)
bool g_bUseNewCanEnage =
    true; // 2002-03-11 S.G. SensorFusion and CanEngage will use the 'GetIdentified' code instead of always knowing the combat type of the enemy
int g_nLowestSkillForGCI =
    3; // 2002-03-12 S.G. Externalized the lowest skill that can use GCI
int g_nAIVisualRetentionTime =
    24 * 1000; // 2002-03-12 S.G. Time before AI looses sight of its target
int g_nAIVisualRetentionSkill =
    2 *
    1000; // 2002-03-12 S.G. Time before AI looses sight of its target (skill related)
float g_fBiasFactorForFlaks =
    100000.0f; // 2002-03-12 S.G. Defaults bias for flaks. See guns.cpp
bool g_bUseSkillForFlaks =
    true; // 2002-03-12 S.G. If flaks uses the skill of the ground troop or not
float g_fTracerAccuracyFactor =
    0.1f; // 2002-03-12 S.G. For tracers, multiply the dispersion (tracerError) by this value
bool g_bToggleAAAGunFlag =
    false; // 2002-03-12 S.G. RP5 have set the AAA flag for NONE AAA guns and have reset it for AAA guns This flag toggle the AAA gun check in the code
bool g_bUseComplexBVRForPlayerAI =
    false; // 2002-03-13 S.G. If false, Player's wingman will perform RP5 BVR code instead of the SP2 BVR code
float g_fFuelBaseProp =
    100.0f; // 2002-03-14 S.G. For better fuel consomption tweaking
float g_fFuelMultProp =
    0.008f; // 2002-03-14 S.G. For better fuel consomption tweaking
float g_fFuelTimeStep =
    0.001f; // 2002-03-14 S.G. For better fuel consomption tweaking
bool g_bFuelUseVtDot =
    true; // 2002-03-14 S.G. For better fuel consomption tweaking
float g_fFuelVtClip =
    5.0f; // 2002-03-14 S.G. For better fuel consomption tweaking
float g_fFuelVtDotMult =
    5.0f; // 2002-03-14 S.G. For better fuel consomption tweaking
bool g_bFuelLimitBecauseVtDot =
    true; // 2002-03-14 S.G. For better fuel consomption tweaking
float g_fSearchSimTargetFromRangeSqr =
    (20.0F * NM_TO_FT) *
    (20.0F *
     NM_TO_FT); // 2002-03-15 S.G. Will lookup Sim target instead of using the campain target from this range
bool g_bUseAggresiveIncompleteA2G =
    true; // 2002-03-22 S.G. If false, AI on incomplete A2G missions will be defensive
float g_fHotNoseAngle =
    50.0f; // 2002-03-22 S.G. Default angle (in degrees) before considering the target pointing at us
float g_fMaxMARNoIdA =
    10.0f; // 2002-03-22 ADDED BY S.G. Max Start MAR for this type of aicraft when target is NOT ID'ed, fast
float g_fMinMARNoId5kA =
    5.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, fast and below 5K
float g_fMinMARNoId18kA =
    12.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, fast and below 18K
float g_fMinMARNoId28kA =
    17.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, fast and below 28K
float g_fMaxMARNoIdB =
    5.0f; // 2002-03-22 ADDED BY S.G. Max Start MAR for this type of aicraft when target is NOT ID'ed, medium
float g_fMinMARNoId5kB =
    3.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, medium and below 5K
float g_fMinMARNoId18kB =
    5.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, medium and below 18K
float g_fMinMARNoId28kB =
    8.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed, medium and below 28K
float g_fMinMARNoIdC =
    5.0f; // 2002-03-22 ADDED BY S.G. MinMAR for this type of aicraft when target is NOT ID'ed
bool g_bOldStackDump =
    false; // 2002-04-01 ADDED BY S.G. Also output the stack dump in the old format when generating a crashlog.
float g_fSSoffsetManeuverPoints1a =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitSSOffset code
float g_fSSoffsetManeuverPoints1b =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitSSOffset code
float g_fSSoffsetManeuverPoints2a =
    4.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitSSOffset code
float g_fSSoffsetManeuverPoints2b =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitSSOffset code
float g_fPinceManeuverPoints1a =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitPince code
float g_fPinceManeuverPoints1b =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitPince code
float g_fPinceManeuverPoints2a =
    4.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitPince code
float g_fPinceManeuverPoints2b =
    5.0f; // 2002-04-07 ADDED BY S.G. Externalize the offset used in the AiInitPince code
bool g_bUseDefinedGunDomain =
    FALSE; // 2002-04-17 ADDED BY S.G. Instead of 'fudging' the weapon domain, if it's set to true, use the weapon domain set in the data file

// 2000-11-24 ADDED BY S.G. FOR THE 'new padlock' code
#define PLockModeNormal 0
#define PLockModeNearLabelColor 1
#define PLockModeNoSnap 2
#define PLockModeBreakLock 4
#define PLockNoTrees 8
int g_nPadlockMode =
    PLockModeNoSnap bitor PLockModeBreakLock bitor PLockNoTrees;

// 2001-08-31 ADDED BY S.G. FOR AIRBASE RELOCATION CHOICE
#define AirBaseRelocTeamOnly 1
#define AirBaseRelocNoFar 2
int g_nAirbaseReloc = 2;

// 2002-01-30 ADDED BY S.G. Pitch limiter for AI activation variable
bool g_bPitchLimiterForAI = true;

// 2002-01-29 ADDED BY S.G. Default timeout for target bubbles
int g_nTargetSpotTimeout = 2 * 60 * 1000;

// 2001-09-07 ADDED BY S.G. FOR RP5 COMPATIBILITY DATA TEST
bool g_bRP5Comp = true;

extern int NumHats;
bool g_bEnableNonPersistentTextures = false;
bool g_bEnableStaticTerrainTextures = false;
//bool g_bEnableAircraftLimits = false; //MI replaced with g_bRealisticAvionics
//bool g_bArmingDelay = false; //MI replaced with g_bRealisticAvionics
//bool g_bHardCoreReal = false; //MI replaced with g_bRealisticAvionics
bool g_bCheckBltStatusBeforeFlip = true;
bool g_bForceSoftwareGUI = false;
//JAM 20Sep03 bool g_bUseMipMaps = false;
bool g_bShowMipUsage = false;
bool g_bUse3dSound = false; // JPO
//bool g_bUse3dSound = true; //       MLR 2003-11-17 Going to hardcode this on
bool g_bOldSoundAlg = true; // JPO // MLR 12/7/2003 - renamebled
int g_nDynamicVoices =
    16; // MLR 1/26/2004 - max # of dynamically allocated voices
bool g_bSoundSonicBoom = 1; // MLR 3/16/2004 - Do sonic boom effect
bool g_bMultiEngineSound = 1; // MLR 5/18/2004 - play a sound for each engine?

bool g_bMFDHighContrast = false; // JPO
bool g_bPowerGrid = true; // JPO
bool g_bUseMappedFiles = false; // JPO
//bool g_bUserRadioVoice = false; // JPO // M.N. transferred into UI/PlayerOp structure
bool g_bNewRackData = true; // JPO
bool g_bBMSRackData = false; // MLR 2/13/2004 -
bool g_bNewAcmiHud = true; // JPO
int g_nLowDetailFactor = 0; // JPO - adjustment to the LOD show at low level
float g_fHUDonlySize =
    0.0f; // FRB - % Size increase of HUD-Only view (% = decimal)

// Artscout - 2026 (#78): D3D12 static-sampler mip LOD bias. Default 0 -- the terrain shimmer turned out to be
// geometric (LOD-overlap z-fight), NOT texture minification (census proved tiles are fully mipped), so biasing
// just softens the world for nothing. Kept as a live FFViper.cfg "MipLodBias" knob (>0 = blurrier mips).
float g_fMipLodBias = 0.0f;
// Artscout - 2026 (#78): GPU-terrain LOD ring overlap width in posts. 0 = geomorph-only (no overlap, no
// terrain-on-terrain z-fight boil -- the shimmer-free state); 4 = old full overlap (hides intermittent holes
// but z-fights). Live FFViper.cfg "TerrainOverlapPosts".
float g_fTerrainOverlapPosts = 0.0f;
// Artscout - 2026 (#79 far-tiles relief): render this many EXTRA coarse LOD ring(s) beyond the default far-tiles
// ring, so the old coarsest gets a geomorph target (kills the horizon height-pop) + relief reaches farther.
// Clamped to the theater map's last far-textured LOD (no untextured horizon holes). Live FFViper.cfg "FarLodExtra".
int g_nFarLodExtra = 1;
float g_fCloudMinHeight = -1.0f; // JPO
float g_fRadarScale = 1.0f; // JPO
float g_fCursorSpeed = 1.0f; // JPO
bool g_bHudFlir = true; // Artscout - 2026: KILL SWITCH for the FLIR raster in the 3D-pit HUD (the picture is drawn into the HUD zone behind the symbology while the FLIR page has it in OPER and the BRT wheel is up). On by default; set 0 if the render path misbehaves on your GPU. "HudFlir".
float g_fFlirCooldown = 600.0f; // Artscout - 2026: seconds the nav pod's FLIR needs after its LEFT HDPT power comes on before it will go to OPER (BMS: 8-15 minutes). 0 = no wait. "FlirCooldown".
float g_fHudFlirTrim = 0.0f; // Artscout - 2026: HUD FLIR boresight trim in degrees (up positive), BMS "BSGT". "HudFlirTrim".
float g_fHudFlirScale = 1.0f; // Artscout - 2026: HUD FLIR field-of-view multiplier (1 = the HUD's own field of view). "HudFlirScale".
bool g_bLink16Hostile = true; // Artscout - 2026: Link 16 aircraft see hostile air tracks the team has spotted on the HSD while an AWACS is up (0 = friendly flights only). "Link16Hostile".
float g_fEcmXmitDegrade = 0.20f; // Artscout - 2026: own radar detection range lost while the jammer transmits in XMIT 2 / 3 (0 = no penalty, 0.2 = 20 percent). "EcmXmitDegrade".
float g_fMinCloudWeather = 1500; // JPO
float g_fCloudThicknessFactor = 4000; //JPO

float g_fdwPortclient = 2937;
float g_fdwPorthost = 2936;

bool g_bEnableUplink = false;
char g_strMasterServerName[0x40];
// Artscout - 2026 (OpenAL): case-insensitive SUBSTRING of the audio output device to open (e.g. "Pimax").
// Empty = system default (OpenAL Soft follows default-device changes, incl. the headset waking up).
char g_strSoundDevice[0x80] = "";
// Artscout - 2026 (VR hands, skeletal): use the XR_EXT_hand_tracking 26-joint skeleton to drive the
// skinned gloves when the runtime reports live hands (bare-hand tracking); the controller-driven
// OPEN/POINT morph pair stays as the fallback. SwapHands flips which mesh each tracked hand wears.
bool g_bVrHandTracking = false; // default OFF -- opt-in (needs a runtime that sends clean hand joints)
bool g_bVrSkinSwapHands = false;
// Artscout - 2026 (VR hands diag): dump raw XR joint geometry (finger extension + pinch distances) to
// OutputDebugString, to tell a runtime-inferred clench pose from a skinning-math bug. "VrHandDump".
bool g_bVrHandDump = false;
// Artscout - 2026 (VR hands): wrist-orientation correction (deg) for the residual model<->XR frame twist.
// yaw = about the palm normal (left/right), pitch = about the knuckle line, roll = about the finger axis.
// 25 = the value tuned in-headset (right palm-up was ~15deg off; 25 lands the whole hand square).
// "VrHandYaw/Pitch/Roll".
float g_fVrHandYaw = 25.0f;
float g_fVrHandPitch = 0.0f;
float g_fVrHandRoll = 0.0f;
// Artscout - 2026 (sensor video, Vulkan): render the TGP/MAV/FLIR sensor scene into the display RTT
// (object pipelines have an RTT variant now). Default ON -- terrain + objects confirmed anchored in the
// MFD zone in-headset; D3D12 keeps its own g_bSensorSceneD3D12 gate. Kill switch if a regression shows.
bool g_bSensorSceneVulkan = true;
int g_nMasterServerPort = 0;
char g_strServerName[0x40];
char g_strServerLocation[0x40];
char g_strServerAdmin[0x40];
char g_strServerAdminEmail[0x40];

char g_strVoiceHostIP[0x40];
char g_strWorldName[0x40] = {"FFVIPER"};
char g_strScrollUpFunction[0x40] =
    "FOVDecrease"; //Wombat778 11-16-2003 swapped FOVIncrease and Decrese.  It was backwards 10-07-2003
char g_strScrollDownFunction[0x40] = "FOVIncrease"; //Wombat778 10-07-2003
char g_strMiddleButtonFunction[0x40] = "FOVDefault"; //Wombat778 10-07-2003


// JB
#ifdef _DEBUG
int g_nNearLabelLimit = 150; // nm M.N.
#else
int g_nNearLabelLimit = 20; // nm
#endif
int g_nACMIOptionsPopupHiResX = 666;
int g_nACMIOptionsPopupHiResY = 581;
int g_nACMIOptionsPopupLowResX = 500;
int g_nACMIOptionsPopupLowResY = 500;
int g_nMaxSimTimeAcceleration = 64; // JB 020315
bool g_bMPStartRestricted = false; // JB 0203111 Restrict takeoff/ramp options.
int g_nMPStartTime =
    5; // JB 0203111 MP takeoff time if g_bMPStartRestricted enabled.
int g_nTaxiLaunchTime =
    2; // Booster 2004/10/12 Taxi takeoff time option, default 2
int g_nFFEffectAutoCenter =
    -1; // JB 020306 Don't stop the centering FF effect (-1 disabled)
bool g_bMissionACIcons =
    true; // JB 020211 Load the correct mission icons for each type of aircraft
float g_fRecoveryAOA =
    35.0F; // JB 020125 Specify the max AOA at which you can recover from a deep stall.
int g_nRNESpeed =
    1; // JB 020123 More realistic No Escape DLZ.  Specify higher g_nRNESpeed to lower calculated RNE ranges.
bool g_bSlowButSafe = false; // JB 020115 Turn on extra ISBad CTD checks
float g_fCarrierStartTolerance =
    20.0f; // JB 020117 How high can an aircraft be off the water to be "on" the carrier.
bool g_bNewDamageEffects = true;
bool g_bDisableFunkyChicken = true;
bool g_bSmartScaling = false; // JB 010112
bool g_bFloatingBullseye = false; // JB/Codec 010115
bool g_bDisableCrashEjectCourtMartials = true; // JB 010118
bool g_bSmartCombatAP = true; // JB 010224
//bool g_bVoodoo12Compatible = false; // JB 010330 Disables the cockpit kneemap to prevent CTDs on the Voodoo 1 and 2.
float g_fDragDilutionFactor = 1.0; // JB 010707
bool g_bRealisticAttrition = false; // JB 010710
bool g_bGtmReserveFarthest = false; // campaign: the ground AI moves up its rear-most reserves first (stock: closest first)
bool g_bWaterObjectiveFix = true; // campaign: ground units stop next to (and capture) objectives on water cells (stock: unreachable, units retry forever)
bool g_bDefendOccupy = false;     // campaign experiments (campsim defendon=1, off = stock): a GORD_DEFEND battalion garrisons the objective's own cell instead of the best cover up to a km away, so a defender is really in the hex an attacker must enter
float g_fCounterLossKm = 0.0F;    // campaign experiments (campsim counterloss=KM, 0 = stock): when an objective falls, battalions of the losing team still ordered to defend it go back for it (stock evaluates that counter-attack only when orders change, so a defender sits beside the lost town for the rest of the war)
bool g_bGarrisonBlocks = false;   // campaign experiments (campsim garblock=1, off = stock): an objective cannot be captured while a battalion of its owner stands in its own cell (stock: ownership flips to whoever walks in, so a garrison cannot hold a town)
bool g_bGtmReserveFix = true; // campaign: reserves are chosen from units still free this cycle (stock: none move up while on the offensive)
bool g_bGtmCaptureFront = true; // campaign: non-secondary enemy objectives on the front line are capture targets too (stock: only secondaries, so a chain of bridges/junctions can block the way for good)
bool g_bSupplyNeedFix = true; // campaign: resupply counts only positive needs, and a squadron's need only its own table's weapon types (stock: off-table stores in reinforcement squadrons stop all battalion resupply)
bool g_bGridPathPartial = true; // campaign: a ground unit follows the partial route when its grid path search hits its length/node limit (stock: discarded, the unit retries the same far waypoint forever)
bool g_bReserveHold = true; // campaign: a reserve battalion on one of our objectives away from the front keeps it (stock: kicked off any non-secondary objective, it fell back 3 links again and again, burning supply)
// Campaign setup proven in campsim (SUPPLY-RESEARCH.md, rounds 23-36); defined where they are used, keyed here.
extern bool g_bStoresNoProd, g_bChinaOwn, g_bNeutralNoUse, g_bNeutralHold, g_bInitIndependent;
extern int g_nSupplyUseMult, g_nTurnMode;
char g_strTeamOffenseBars[0x100] = ""; // campaign: per-team initiative an offensive needs, "T:BAR,T:BAR" (e.g. "1:40,2:40,3:40,5:30,6:15"); a team not listed uses CounterAttackInitiative. "TeamOffenseBars".
bool g_bSupplyStocks = false; // campaign experiment: depots and army bases hold regional stocks of supply and fuel that battalions draw down and the national pool refills; they stop producing unless StoresProduce
bool g_bStoresProduce = false; // campaign experiment (with SupplyStocks): depots and army bases keep producing into the pool as well
int g_nProdCutTeam = 0; // campaign experiment: this team (1-7; 0 = none; 8 = every team, supply and fuel) makes ProdCutPct % of the supply its factories, ports and stores would. "ProdCutTeam".
extern int g_nZoc; // gndunit.cpp: ZoneOfControl
extern int g_nTargetInRange; // gndunit.cpp: TargetInRange
extern int g_nTeamSpotFire; // update.cpp: TeamSpotFire
extern int g_nHoldReleaseKm; // gtm.cpp: HoldReleaseKm
extern int g_nCaptureNextKm; // gtm.cpp: CaptureNextKm
extern int g_nAdFollowFront; // gndunit.cpp: AdFollowFront
extern bool g_bAttackersAttack; // gtm.cpp: AttackersAttack
extern bool g_bSupportNoCapture; // gndunit.cpp: SupportNoCapture
extern int g_nWeaponMaxAlt; // unit.cpp: WeaponMaxAlt
extern bool g_bUnitLogicFixes; // unit.cpp: UnitLogicFixes
extern bool g_bAirDetectFixes; // unit.cpp: AirDetectFixes
bool g_bSupplyLogicFixes = false; // supply/find/battalio: fix replacement-pool deletion bug, FindNearestSupplySource team check, and ground fuel-to-supply leak. "SupplyLogicFixes".
int g_nOffSupCheat = 1; // team.cpp: 0 = no StartOffensive supply/replacement top-up (stock 1). "OffSupCheat".
bool g_bRailFixes = false; // railnet.cpp: supply trains don't steal aircraft FuelAvail, supply allied battalions at railhead, fix s==1 truncation. "RailFixes".
bool g_bSeparatedEconomy = false; // supply.cpp: Factories/Ports produce only (no Depot/ArmyBase production, no free AUTOMATIC_SUPPLY at 0 prod); Depots gate ground supply delivery; Army Bases gate ground replacements. "SeparatedEconomy".
bool g_bGroundCombatVfx = false; // 3D VFX: staggered distant artillery/armor barrages at target, close-up tank muzzle flashes & burning wrecks, long-range battle smoke, and night terrain flash lights. "GroundCombatVfx".
bool g_bWeatherSmoothFix = false; // Weather/Cloud fixes: defer cloud-shadow mask destroy to stop flicker, smooth front severity & overcastFade (no 1-ms snaps), show overcast ceiling from underneath, and smoothly thicken in-cloud fog + puffs across stratusDepth. "WeatherSmoothFix".
int g_nCampaignPkgPreRampMins = 0; // campaign UI: when > 0, new packages default takeoff to RampStartMinutes + this many minutes from now (e.g. 5 = 5 min before ramp to edit munitions); 0 = stock (2 min / 1 min). "CampaignPkgPreRampMins".
bool g_bCampaignUiFixes = false; // campaign UI overhaul: fixes stale right-click popup coords, overlay wipe on threat toggle, enemy-only threat rings, Priorities reset scope, Package dialog bugs, rich ATO target+TOT+preview+join, clickable news feed, campaign hotkeys, and active battle/offensive arrow overlay. "CampaignUiFixes".
bool g_bNavalFixes = false; // campaign naval fixes: allied port usage, NORD_STATION docking/resupply/fuel, ChooseTarget SetCombat fix, carrier XY sync & sunk-carrier ZapAirbase/AirbaseOperational, Aegis Cruiser/Destroyer GCI, port damage & naval blockade on sea supply. "NavalFixes".
int g_nNavalTactics = 0; // campaign naval tactics: 0 = stock/off (NTM Task is no-op), 1 = active NTM orders (SAG intercept NORD_ATTACK, shore bombardment NORD_BOMBARD, carrier standoff withdrawal). "NavalTactics".
bool g_bNavalConvoys = false; // campaign maritime logistics: tankers & supply ships run rear-to-front coastal delivery corridors (e.g. Najin->Wonsan, Sinuiju->Haeju), delivering real fuel to coastal airbases/pool and real supply to coastal frontline battalions. "NavalConvoys".
int g_nNavalConvoyRespawnH = 0; // campaign maritime logistics: hours between spawning replacement tanker/supply convoys on under-served rear-to-front coastal corridors (0 = no spawning, e.g. 18 = spawn/respawn every 18h while rear port >25% status). "NavalConvoyRespawnH".
int g_nNavalConvoyLoad = 60; // campaign maritime logistics: fuel or supply units delivered by one full-strength convoy arriving at a forward port (scaled by surviving hulls and port status). "NavalConvoyLoad".
float gSepDepotFracPub[8] = {1,1,1,1,1,1,1,1};
float gSepArmyBaseFracPub[8] = {1,1,1,1,1,1,1,1};
int g_nProdCutPct = 100; // campaign experiment: see ProdCutTeam. "ProdCutPct".
bool g_bProdCutGndFuel = false; // campaign experiment: the cut team's ground units also get ProdCutPct % of their fuel top-up to supply. "ProdCutGndFuel".
int g_nPortCargoHours = 0; // campaign experiment: a port or naval base produces supply only if one of its side's tankers, cargo or supply ships docked there in the last this-many hours, and then scaled by the share of those ships still afloat (a side that starts with none gets nothing from its ports); 0 = off. "PortCargoHours".
bool g_bAirReinforcementFix = false; // campaign: an air squadron that arrives as a reinforcement joins the list the ATM tasks from (stock: never -- every air reinforcement sat idle all war), and one with no base gets its side's nearest carrier group, else airbase. "AirReinforcementFix".
float g_fAirFuelDays = 0.0f; // campaign: 0 = stock (squadron fuel is tracked but never tested); D > 0 = a squadron holds D days of AirFuelRates fuel, is topped up from the national fuel pool at launch and builds no sortie when it still cannot cover two aircraft. "AirFuelDays".
char g_strAirFuelRates[0x100] = ""; // campaign: "TEAM:UNITS,..." fuel units one aircraft of that team draws at launch per day (Korea Rolling Fire, measured: "2:382,4:1528,5:909,6:668"); a team not listed has no air fuel model. "AirFuelRates".
bool g_bAirFuelAware = false; // campaign: air tasking passes over a squadron the fuel model would refuse and gives the request to the next squadron (needs AirFuelDays). "AirFuelAware".
char g_strAirliftFuelPct[0x100] = ""; // campaign: "TEAM:PCT,..." an airlift landing of that team keeps this percent of its fuel credit (stock 100: fuel from nothing). "AirliftFuelPct".
extern bool g_bAmmoPools; // battalio.cpp: 1 = battalions count guided weapons and 75 mm+ shells in pools refilled through supply (0 = stock). "AmmoPools".
extern int g_nAmmoLoad, g_nAmmoWeight; // battalio.cpp: pool size as % of the listed load (100); supply need per empty pool as % of the unit's vehicles (100). "AmmoLoad", "AmmoWeight".
extern int g_nOffFuelCheat; // team.cpp: 1 = a ground offensive tops up the attacker's fuel pool and caps the enemy's (stock); 0 = off. "OffFuelCheat".
char g_strReinforceHold[0x100] = ""; // campaign: "TEAM:EVENT,..." -- a team's reinforcement clock stands still until that trigger-script event fires (e.g. "2:12": Blue's reinforcements come after Russia joins in chn_appr2), then runs on. "ReinforceHold".
char g_strReinforceForwardTypes[0x100] = ""; // campaign: aircraft types ("F-16,...", substring of the name) whose arriving reinforcement squadrons are based at their side's most forward airbase (nearest enemy ground, status 50%+). "ReinforceForwardTypes".
int g_nStartSupplyTeam = 0; // campaign: this team's (1-7; 0 = none) battalions begin a new campaign at StartSupplyPct % supply instead of the team's start level. Applied once, when the campaign starts; saves keep what they have. "StartSupplyTeam".
int g_nStartSupplyPct = 100; // campaign: see StartSupplyTeam. "StartSupplyPct".
int g_nStoreCapPct = 100; // campaign experiment (SupplyStocks): a store holds this percent of its class DataRate in supply points (and the same in fuel)
int g_nStoreFillPct = 10; // campaign experiment (SupplyStocks): most a store takes from the pool per production call, percent of its capacity
bool g_bAirliftRunway = true; // campaign: an airlift landing is credited only if the airbase it lands at has a runway that is not destroyed (stock: credited anyway)
bool g_bAirliftNeed = true; // campaign: an airlift landing adds supply, fuel and replacements only up to what units within 40 km of the airbase (and the squadrons based there, for replacements) are short of (stock: a flat credit from nothing, ~25% of DPRK supply and ~80% of its replacements)
bool g_bReplSplitFix = true; // campaign: replacements are split between squadrons and ground units as w*air / (w*air + ground) with w = RelSquadBonus (stock: min(1, w*air share), so once aircraft are a quarter of a team's shortfall its ground units get no replacements at all: DPRK ground got 3 vehicles in 5 days, ROK thousands)
bool g_bSupplySplitShares = true; // campaign: the supply pool is shared between ground units and squadrons by what each actually uses, each with its own ratio (stock: one ratio over everyone's need, which squadrons' unused stores gap dominates)
bool g_bReserveNoPullback = true; // campaign: idle healthy battalions within 25 km of the front hold instead of taking a reserve order 20-60 km back (stock: the front-most idle units were the ones sent back)
bool g_bAlertScramble = false; // campaign: an alert flight may scramble against an intercept with the 2 planes it has (stock: requests want 4, so alert flights never launched)
bool g_bInitTrueLosses = false; // campaign: initiative counts vehicles actually destroyed (stock: start minus current, which reinforcements hide)
int g_nGtmCaptureMaxKm = 0; // campaign: capture targets farther than this many km are not offered to a battalion (0 = stock: any distance)
bool g_bGtmCaptureBestScore = true; // campaign (Andrew 2026-10-05, campsim: capture trips median 45 -> 31 km, >100 km 15.4% -> 2.1%): like GtmCaptureNearest, but the best-scoring valid capture target within reach (the GTM's own target score), nearest on a tie
bool g_bArtFollowFront = false; // campaign: artillery without a brigade follows the nearest friendly battalion in the fight (ArtFollowUnit, gndunit.cpp); off = stock
bool g_bSupplyChargeFix = false; // campaign: a refused move step costs no supply, and firing keeps the fraction of its supply cost (unit.cpp); off = stock
int g_nArtFollowKm = 0; // campaign: with ArtFollowFront, how far a gun looks for a friendly attack/defence to follow, km (0 = no limit)
bool g_bGtmCaptureNearest = false; // campaign: a battalion sent to capture something beyond GtmCaptureMaxKm (60 if unset) attacks the nearest valid target instead
int g_nCaptureInitiative = 5; // campaign: initiative points the captor takes from the loser per objective captured (stock 5)
char g_strAlliedCounterTeams[0x100] = "6"; // campaign: teams that may use AlliedCounterattack / AlliedCapture, comma-separated team numbers (6 DPRK). "AlliedCounterTeams".
bool g_bAlliedCapture = false; // campaign (AlliedCapture): allied armies folded into a team (China into DPRK) at the front get capture orders of their own while the team stays defensive
bool g_bAlliedCounterattack = false; // campaign (AlliedCounterattack): when allied armies folded into a team (China, Russia into DPRK) have arrived at the front, the team launches a full counteroffensive whatever its initiative
int g_nAlliedCounterMin = 8; // campaign: how many allied battalions near the front start it (AlliedCounterMin)
int g_nAlliedCounterRestH = 0; // campaign: hours the team rests between allied counteroffensives (AlliedCounterRestHours)
int g_nAlliedCounterKm = 80; // campaign: how near the front counts, km (AlliedCounterKm)
int g_nCounterAttackInitiative = 0; // campaign: a defending side with at least this initiative may launch a full counteroffensive (0 = stock: never while the enemy is attacking)
float g_fEnemyTownPathCost = 4.0f; // campaign: ground route cost multiplier through an enemy town or an objective under an enemy-held parent (stock 4)
bool g_bGtmKeepCapture = true; // campaign: a battalion keeps a capture order while its target is still a valid one (stock: re-planned every cycle)
bool g_bSupplyExactLoss = true; // campaign: supply road losses computed once per trip, not truncated per node (stock: small shipments vanish)
bool g_bSupplyNews = true; // campaign: news line when a side's war industry, fuel output or front-line supply changes tier (strings 1870-1880 in the campaign's Strings.txt; stock: silent)
bool g_bPlayerGroundHold = false; // Artscout - 2026 (WORK IN PROGRESS, off by default): a battalion the player moves on the campaign map keeps that order until it arrives or breaks. campsim holdtest: some held units stop moving, see WIP-NOTES.md
bool g_bIFFRWR = false; // JB 010727
int g_nRelocationWait = 3; // JB 010728
int g_nLoadoutTimeLimit =
    120; // JB 010729 Time limit in seconds before takeoff when you can change your loadout.
float g_fLatitude = 38.0f; // JB 010804 now set up by the theater
int g_nYear = 2004; // JB 010804;
int g_nDay = 135; // JB 010804
bool g_bSimpleFMUpdates =
    false; // JB 010805 // These update cause bad AI behaviour, see afsimple.cpp
bool g_b3dDynamicPilotHead = false; // JB 010804
// JB 010802
bool g_b3dCockpit = true;
bool g_b3dMFDLeft = true;
bool g_b3dMFDRight = true;
bool g_bRWR = true;
bool g_bBrightHUD = false;
#if 0
bool g_b3dHUD = true;
bool g_b3dRWR = true;
bool g_b3dICP = true;
bool g_b3dDials = true;
float g_f3dlMFDulx = 18.205f;
float g_f3dlMFDuly = -7.089f;
float g_f3dlMFDulz = 7.793f;

float g_f3dlMFDurx = 18.205f;
float g_f3dlMFDury = -2.770f;
float g_f3dlMFDurz = 7.793f;

float g_f3dlMFDllx = 17.501f;
float g_f3dlMFDlly = -7.089f;
float g_f3dlMFDllz = 11.816f;

float g_f3drMFDulx = 18.181f;
float g_f3drMFDuly = 2.834f;
float g_f3drMFDulz = 7.883f;

float g_f3drMFDurx = 18.181f;
float g_f3drMFDury = 6.994f;
float g_f3drMFDurz = 7.883f;

float g_f3drMFDllx = 17.475f;
float g_f3drMFDlly = 2.834f;
float g_f3drMFDllz = 11.978f;
#endif
// JB
int g_nNoPlayerPlay = 2; // JB 010926
bool g_bModuleList = false; // JB 010101

int g_npercentage_available_aircraft = 75; //me123
int g_nminimum_available_aircraft = 4; //me123
int g_nMaxVertexSpace = -1; // JPO - graphics option
int g_nMinTacanChannel = 70; // JPO - tacan variable for other theaters.
int g_nFlightVisualBonus = 1; // JPO - flight visual detection bonus

int g_nChatterInterval =
    5; // FRB  - Interval between certain chatter messages (seconds).  Reduces chatter noise.
// Cobra - SFX display limits
int g_nSfxLODCutoff = 800;
int g_nSfxLODDistCutoff = 6000;
int g_nSfxLODTotCutoff = 8000;
// Cobra - PS list purge interval (msec)
int g_nPSPurgeInterval = 60000;
// Cobra - Use old dust trail SFX
bool g_bOldDustTrail = false; // 1 = use old dust trail (from trail.txt)
bool g_bHearThunder = true; // Cobra - 1 = Play thunder.wav 0 = no thunder sound
int g_nPSKillFPS =
    0; // Cobra - Stop PS effects when FPS drops below g_nPSKillFPS
bool g_bHighSFX =
    false; // Cobra - Switch between internal high-activity and low-activity PS effects
bool g_bWaterShader =
    false; // #12: DEFERRED -- water shimmer in the screen path emphasized
// the per-tile texture grid and the near/far LOD seam (see water-shader memory). Off by
// default; the STATE_WATER/FF_WATER infrastructure is parked for a proper future pass
// (continuous world coords + unified near/far). Enable with FFViper.cfg "WaterShader 1".
// Artscout - 2026: #44 view-dependent canopy glass reflection. The palID==2 cockpit "reflection"
// was a flat painted overlay (constant alpha) that looked stuck to the glass. ON: modulate its alpha
// by the facet's grazing angle to the eye so the glint shifts with the view/head (VR). OFF
// ("CanopyReflect 0"): the original flat reflection. On by default.
bool g_bCanopyReflect = true;
// Artscout - 2026: HUD collimation control. The "infinite projection" offset (vcock.cpp) shifts the
// HUD symbology by the head position so it stays world-aligned (collimated) under 6DOF head movement
// (TrackIR/VR/bobbing). g_bHudCollimate gates it; g_fHudCollimateScale tunes the strength (1.0 = the
// original formula). Larger scale exaggerates the parallax shift -- useful to see/verify the effect.
bool g_bHudCollimate = true;
float g_fHudCollimateScale = 1.0f;

// Artscout - 2026 (VR HUD 3D glass): TRUE optical collimation of the HUD symbology. Instead of the flat
// "infinite projection" 2D origin shift (g_bHudCollimate, a fake parallax on the glass plane), this maps
// the HUD RTT canvas into the world OFFSET BY THE EYE so the eye position cancels in projection: the
// symbology sits at infinity along the aircraft boresight -- no per-eye convergence, stable under head
// translation, conformal with the outside world (FPM/pitch ladder overlay the real horizon). Self-
// contained: enabling it implies the world-frame RTT camera (the #61 depth path), so g_bVrRttWorldCam is
// NOT required. VR only (per-eye); flat path untouched. Default OFF. FFViper.cfg "Hud3DGlass". The fake
// 2D collimation is auto-disabled for the HUD when this is on.
bool g_bHud3DGlass =
    true; // Artscout - 2026: headset-confirmed default ON (VR-only, flat path untouched)
// Artscout - 2026 (VR HUD 3D glass): tint of the physical combiner glass plate drawn over the HUD canvas
// (a faint green semi-transparent quad, so the glass reads as glass). Alpha = visibility; 0 disables the
// plate (symbology only). FFViper.cfg "Hud3DGlassTint" (alpha). Subtle by default. RGB fixed greenish.
float g_fHud3DGlassTint = 0.10f;
// Artscout - 2026 (VR HUD 3D glass): Fresnel -- how much MORE the glass shows at grazing view angles
// (looking at the combiner from above/the side) vs head-on. 0 = flat (constant tint); higher = stronger
// edge-on reflection, like real glass. FFViper.cfg "Hud3DGlassFresnel".
float g_fHud3DGlassFresnel = 2.5f;
// Artscout - 2026 (VR HUD 3D glass): size of the glass plate (and the stencil aperture) relative to the
// HUD canvas. 1.0 = exactly the symbology canvas; >1 grows it toward the real combiner edges. Both the
// tint AND the clip aperture scale (so growing it never clips useful symbology). FFViper.cfg "Hud3DGlassSize".
float g_fHud3DGlassSize = 1.15f;
float g_fHud3DGlassTop =
    0.85f; // Artscout - 2026: #76 scale the glass-plate/aperture TOP half (0..1) so the tint doesn't poke above the HUD frame (bottom is depth-clipped by the ICP)
bool g_bGpuTerrain =
    true; // Artscout - 2026: #78 -- draw terrain as GPU world-space geometry (VS_Object, real depth) instead of the CPU screen-space path. Default ON (override via cfg "set g_bGpuTerrain 0").
bool g_bTerrainMeshShader =
    true; // Artscout - 2026: #78 -- build the terrain grid in a mesh shader from the GPU clipmap instead of on the CPU. Needs SM6.5/MeshShaderTier1 (D3D12) or VK_EXT_mesh_shader (Vulkan); falls back to the CPU path when absent. Default ON (override via cfg "set g_bTerrainMeshShader 0").
int g_nTileActivateMeshPerFrame =
    24; // Artscout - 2026: #78 -- tile activations per frame for the MESH terrain path. Its own budget because the mesh path costs one DispatchMesh no matter how many tiles are live, so the per-tile draw calls that forced the legacy budget (3) are gone; too low and posts keep the "no tile" answer for whole re-scan cycles (brown underlay).
bool g_bTerrainMeshDebugTint =
    false; // Artscout - 2026: #78 -- flat per-LOD tint on the mesh terrain, bypassing tiles and lighting. Tells "no geometry" apart from "geometry drawn black": if the tint shows, the grid is there and the problem is the texture/light path.
bool g_bObjZBiasEnable =
    true; // Artscout - 2026: honour each BSP surface's own dwzBias in the object pass. The models use it to lift coplanar detail (decals, panel plates, thin fins) off the surface underneath; D3D7 pushed it through D3DRENDERSTATE_ZBIAS and the port dropped it, so those surfaces z-fight and flicker as the camera moves. 0 = the old pass-wide bias only.
int g_nObjCullMode =
    1; // Artscout - 2026: back-face culling for object surfaces, D3D7 parity. 0 = no cull (the port's old behaviour; thin double-wound fins then rasterise BOTH windings at the same depth and the tie-break flickers them between lit and unlit), 1 = cull the reflected back face (correct -- see RENDER-LIGHTING.md), 2 = cull the other side (wrong on this projection; makes ground/pavement disappear). The port's clip projection carries a deliberate reflection (RH->LH, det=-1, the Flip in Render3D::SetFOV), which REVERSES screen-space winding, so D3D7's cull-back is the port's CULL_FRONT. The pit keeps mode 0 regardless (m_SurfacePit).
bool g_bObjLightMasks =
    true; // Artscout - 2026: honour the model's per-light flags in the object light set. OwnLight = the light may only light its own object (F-16 nav/formation lights -- no spill onto stores); NotSelfLight = it must NOT light its own object (anti-collision strobe, muzzle/explosion particle lights). D3D7 honoured both; the port dropped them, so the F-16 lit itself with its own strobe (external model flashes white with every pulse) and wingtip lights bled onto nearby stores. 0 = old flag-blind behaviour.
bool g_bObjSpotCones =
    true; // Artscout - 2026: apply spot-light cones to object lighting (Params.y=2). Every port light was uploaded as an omni point, so the F-16's anti-collision beacon (D3DLIGHT_SPOT, ~5 deg beam, 1500 ft range) lit the whole jet and every store within 1500 ft. 0 = old point approximation.
bool g_bObjCullPit =
    true; // Artscout - 2026: also apply g_nObjCullMode to objects drawn from the VB manager's PIT list (the 3D pit AND everything attached to it -- CockAttachWeapons/VCock_DrawThePit run under SetPitMode(true), so the player's own wing stores ride the pit path). This is the one that matters for the missile fin flicker: the fins are two near-coincident faces of a thin plate, and with culling they were still drawn unculled because they were on the pit path. 0 = keep the old no-cull for pit-list draws.
bool g_bObjFog =
    true; // Artscout - 2026: distance-fog the lit world objects (buildings, vehicles, aircraft) like the terrain. The D3D12 backend only ever fogged the terrain, so distant buildings stood out as black silhouettes on hazed ground whenever their shaded side faced you. 0 = the old unfogged objects.
bool g_bObjPixelLight =
    true; // Artscout - 2026: evaluate object lighting PER PIXEL instead of per vertex (FF_PIXELLIGHT). The light model does not change; the sun + point/spot lights (and the Blinn-Phong specular) are computed in the pixel shader from the interpolated world normal/position/view vector. Per-vertex Gouraud is what smears a small lamp's colour across whole low-poly panels -- e.g. the F-16's air-intake light (range 3 ft) washing a multi-foot fuselage triangle red. 0 = legacy per-vertex lighting.
float g_fHorizonFillerMinAlt = 30000.0f; // see FloatOpts "HorizonFillerMinAlt"
float g_fHorizonHazeMatch = 1.0f; // see FloatOpts "HorizonHazeMatch"
float g_fLinearLighting = 0.0f; // see FloatOpts "LinearLighting"
float g_fObjSpecPowerCap = 0.0f; // see FloatOpts "ObjSpecPowerCap"
bool g_bWorldShadow = false; // see BoolOpts "WorldShadow"
int g_nWorldShadowRes = 4096; // see IntOpts "WorldShadowRes"
float g_fWorldShadowReach = 0.0f; // see FloatOpts "WorldShadowReach"
float g_fWorldShadowStrength = 0.85f; // see FloatOpts "WorldShadowStrength"
bool g_bPitShadow =
    true; // Artscout - 2026: cockpit sun shadows. The 3D pit BSP is replayed depth-only into a small sun-space shadow map once per flush, and the cockpit branch of the object pixel shader darkens only the SUN term where the pit occludes it (ambient/lamps are untouched). The map is fitted to the pit model's own bounding box in MODEL space, so it is independent of camera and aircraft attitude -- only the sun direction in the pit frame changes it. 0 = no cockpit shadows (the PS returns unshadowed).
bool g_bCloudShadow =
    true; // Artscout - 2026: cumulus shadows. RealWeather rasterises the cumulus puffs it draws into a top-down cover mask; the terrain and object pixel shaders walk from each point toward the sun to the cloud plane and darken the SUN term by the cover there (ambient untouched). Ground, objects and the 3D pit alike. 0 = none.
float g_fCloudShadowStrength =
    0.8f; // Artscout - 2026: how much of the sun a full cumulus takes away (1 = all of it, 0 = no darkening).
bool g_bCloudShadowLog =
    false; // Artscout - 2026: log the cloud shadow mask (rebuilds, puff count, plane, sun) to FFDebug.log.
bool g_bToneMapGT7 =
    true; // Artscout - 2026: HDR scene + Gran Turismo 7 tone mapping (D3D12). The 3D scene renders into an FP16 target instead of the 8-bit back buffer / XR eye image, so additive glows, lamps, specular and the afterburner are no longer clipped at 1 by the target; at the 3D -> 2D boundary the GT7 operator (Polyphony's reference, ICtCp) rolls those highlights off and hue-preserves them, then the HUD / 2D pit draw on top un-curved. Scene 1.0 is placed on GT7's SDR paper white, so mid-tones look as before. 0 = the old 8-bit scene, bit for bit.
float g_fPitShadowFitReach =
    7.0f; // Artscout - 2026: the cockpit shadow map is fitted to a box of +-this (feet) around the pit model origin, which is the pilot's eye. It used the pit's parent-record bbox, which is stale (claims x -21..1.1; the LOD really spans -52..14), so the glare shield, instrument panel and MFDs ahead of x = 1.1 were outside the map. 7 ft covers the canopy bow/frame, glare shield and seat with a tighter (sharper) fit than before. 0 = the old parent-record box.
float g_fMfdGlare =
    0.25f; // Artscout - 2026: sun glare on the MFD glass (D3D12). The displays are self-lit and never react to shade by themselves; this adds the sunlight their glass reflects -- sun colour x N.L x this -- as a veil, masked per pixel by the cockpit shadow map, so an MFD in direct sun washes out and one in the canopy-bow shadow stays crisp. 0 = off.
float g_fSunTodTint =
    1.0f; // Artscout - 2026: colour the sun (diffuse + specular glint on objects, the pit and the mesh terrain) with the hue of the time-of-day table's TextureLighting -- orange at sunset, slightly cool at noon. The D3D7-era sun colour was white at every hour, so the sunset glint on the jet stayed white while the ground went orange. 0 = white sun (old).
float g_fSunTodDimRef =
    0.6f; // Artscout - 2026: dim the sun as the TOD TextureLighting falls below this level (its brightest channel). Daytime sits above it (noon 0.85), so only dusk/dawn change: 18:45 -> x0.83, 19:00 -> x0.42, 19:30 -> x0.13. The table itself keeps Diffuse 0.45 / Specular 1.3 until the sun is on the horizon. 0 = no dimming (old).
float g_fToneMapExposure =
    1.0f; // Artscout - 2026: exposure into the GT7 curve (multiplies the scene before tone mapping). 1.0 = scene white sits on paper white: mid-tones unchanged, highlights clip at ~1.5x white. Lower it to buy highlight headroom (everything darkens), raise it for a brighter, more compressed image.
bool g_bCpuTerrainXform = false; // see BoolOpts "CpuTerrainXform"
int g_nHitchMs = 40; // see IntOpts "HitchMs"
float g_fTerrainRingScale = 1.0f; // see FloatOpts "TerrainRingScale"
int g_nVrEyeOverlap = 0; // see IntOpts "VrEyeOverlap"
bool g_bVrHmcsQuad = true; // see BoolOpts "VrHmcsQuad"
float g_fVrHmcsQuadHalfFov = 35.0f; // see FloatOpts "VrHmcsQuadHalfFov"
float g_fVrHmcsQuadDist = 60.0f; // see FloatOpts "VrHmcsQuadDist"
float g_fTerrainLightGain =
    1.25f; // Artscout - 2026: multiplier on the terrain's sun lighting (ambient + sun*N.L). The ground was lit twice: the tile is first scaled by the time-of-day level (0.64 in the 2026-10-10 midday shot) and then by ambient 0.32 + diffuse ~0.6 * N.L 0.78 = ~0.8, so flat ground came out ~0.51 of the texture, about 20% under the stock game (which applied the level once). 1.25 restores that for flat ground at midday; slopes still shade relative to it. 1.0 = the previous look.
float g_fPitShadowStrength =
    1.0f; // Artscout - 2026: how much a fully occluded sun texel darkens the cockpit surface. 1.0 = the sun term goes to zero in shadow (hard reality), lower = the shadow is filled by the surface's own ambient. Tunable in flight; a little under 1 usually reads best because the pit is dark already.
bool g_bLightFalloffD3D7 =
    true; // Artscout - 2026: use each dynamic light's AUTHORED D3D7 attenuation (1/(a0 + a1*d), cut at its range) instead of the port's hard linear ramp (1 - d/range). The ramp is what made the pit's own lamps read as dead: the F-16 pit's flood/instrument lights are authored with a 2.2-unit range inside a 22-unit pit, so the ramp lit a 2-unit ball and the flood knob appeared to do nothing. 0 = old ramp (the fallback for lights whose data has no falloff, e.g. the tail strobe, is automatic either way).
float g_fDisplayNightLevel =
    0.4f; // Artscout - 2026: brightness of the self-lit RTT displays (MFDs, DED, PFL, RWR) in full darkness, rising to 1.0 in daylight (VirtualDisplay::DrawRttQuad). They used to composite at a flat 1.0 whatever the time of day. The HUD is exempt -- it has its own ambient-driven brightness. 1.0 = the old behaviour.
float g_fPitFillScale =
    1.0f; // Artscout - 2026: scale on the 3D pit's flood/instrument fill (CockpitManager::GetCockpitFill). 1.0 = the same values the 2D pit art is tinted by; raise for a stronger knob effect, 0 to disable the fill and judge the model's own lamps alone.
float g_fPitFillReach =
    10.0f; // Artscout - 2026: how far the pit fill reaches, in MODEL units, from the pilot's eye (the pit is drawn camera-relative, so that is the fill's distance). The fill is a lamp at the eye, not an ambient: too far and it lights the nose/wings the pit LOD carries for the view out of the canopy ("the cockpit lights light the whole plane"), too near and the panel misses it. The F-16 pit is ~22 units long with the panel a few units ahead.
bool g_bObjEmissiveAll =
    true; // Artscout - 2026: take the EMISSIVE material from the vertex COLOR2 (dwSpecular) on EVERY object surface, as D3D7 did (EMISSIVEMATERIALSOURCE = D3DMCS_COLOR2 for the whole object pass; only a SwEmissive surface whose switch is OFF fell back to D3DMCS_MATERIAL = no glow). The port had it inverted -- emissive ONLY on SwEmissive surfaces -- and the models put their lamp LENSES on plain surfaces: the F-16CJ's intake nav lamps are one untextured Alpha fan (node 55576) whose vertices are black diffuse + 0xFFFF0000/0xFF00FF00 emissive, fading to alpha 0 at the rim. With the emissive dropped that fan drew as an OPAQUE BLACK star in the middle of its own red glow -- the "black sprite"/"grey box" at the lights. The landing-light beam cone and the afterburner plume cones are authored the same way. 0 = the port's behaviour (emissive only on SwEmissive surfaces).
bool g_bPitEmissive =
    false; // Artscout - 2026: also apply the D3D7 blanket COLOR2 emissive to 3D COCKPIT surfaces. Off, because the pit's COLOR2 is not the same thing as the world's. On the external F-16 a bright COLOR2 always comes with a BLACK diffuse -- the lamp lens has nowhere else to keep its colour. The pit's main tub (LOD 4105 node@120) carries COLOR2 on nearly every vertex and only its 915 brightest are black-diffuse lamps (the caution panel and its red warnings); the 1345 just below them -- 0x9A9E9E, 0x7F7F7F, 0x656565, spread over the whole tub -- are painted structure carrying BAKED SHADING. Adding that unmodulated lights the cockpit with every lamp switched off. 1 = treat the pit like the world (the lit legends glow, and so does the structure).
bool g_bLightSprites =
    false; // Artscout - 2026: draw a small additive glow at every active dynamic light's position, a SYNTHETIC lamp source for lights whose model carries no lens geometry (the F-16CJ's wingtip nav lights are a 1-pixel POINTLIST and nothing else). Off by default: with ObjEmissiveAll the models' own lens geometry is back, and a sprite on top of it double-lights the lamp. 1 = sprites on.
float g_fLightSpriteSize =
    1.0f; // Artscout - 2026: light-sprite size multiplier. The sprite is 0.35 x the light's authored range x this, clamped to 0.15..4 world units. 0.5 = small bright points, 2.0 = big soft glows.
float g_fLightSpriteGain =
    1.0f; // Artscout - 2026: light-sprite brightness multiplier on the light's diffuse colour (additive). Raise if the lamps should read brighter than their light does.
float g_fLightAmbient =
    1.0f; // Artscout - 2026: scale on each dynamic light's own AMBIENT term (D3DLIGHT7::dcvAmbient). D3D7 lit a vertex with matEmissive + matAmbient*lightAmbient + matDiffuse*sum(N.L); the port carried only the diffuse, so the ~1/3-strength ambient every shipped lamp is authored with (the F-16's nav lights are diffuse 0.51 / ambient 0.17) was dropped. That term has NO N.L, which is exactly what lifts a lamp's own housing and the skin it sits flush against -- geometry the diffuse term leaves black because the light is tangential to it (or, for a POINTLIST lamp, because the vertex normal is 0,0,0). 0 = the port's diffuse-only behaviour.
float g_fLightFalloffReach =
    8.0f; // Artscout - 2026: how far past its AUTHORED range a lamp with no falloff term in its data (a1 == 0: the F-16's nav lights and tail strobe) is allowed to reach, as a multiple of that range. LightFalloffD3D7 synthesises a1 = a0/range for these, so the lamp is about half strength at its authored range and this multiplier sets the shader's hard cutoff. 8 gives a wide, soft wash (a 3 ft nav lamp still lights skin 24 ft away, which is why the whole forward fuselage reddens); 1 is D3D7's literal behaviour (flat to the range, nothing past it); 2-3 is the middle. The per-object cull still uses the authored range, so this only widens the falloff within an object already picked as a receiver.
int g_nObjZBiasStep =
    60; // Artscout - 2026: depth-bias units added per dwzBias bucket (reversed-Z, so this pulls toward the camera). Bigger = more separation but more risk of detail floating visibly off curved surfaces; the pass-wide object bias is 100 for scale.
bool g_bAutoBuildVoiceBank =
    true; // Artscout - 2026: on first run, if sounds/falcon_pcm.tlk is absent, generate it from falcon.tlk by running the 32-bit helper st80conv.exe beside the exe. ST80 has no 64-bit build, so without the PCM bank radio chatter is silent on x64 and only subtitles come through. One-off, ~8s, and every failure path falls back to the old ST80 behaviour. 0 = never spawn the helper.
bool g_bVsyncVrMirror =
    false; // Artscout - 2026: vsync the DESKTOP MIRROR during a VR session. Off: the mirror presents untorn-be-damned and the headset compositor alone paces the frame (xrWaitFrame). On (the old behaviour) the mirror's vsync caps the entire loop at the DESKTOP's refresh -- a 60 Hz monitor holds the app to 60 fps no matter what the headset is running at, so the runtime reprojects every frame and world-locked geometry judders while the cockpit stays smooth. Only set this if the untorn mirror matters more than headset smoothness (e.g. recording the mirror window).
// Artscout - 2026: radio subtitle placement (OTWDriverClass::DrawSubTitles). Viewport NDC: x -1 = left edge,
// y +1 = top edge. The stock spot (-0.95, 0.84) was chosen for a 4:3 monitor and sits far too high in a headset,
// where the vertical FOV is much larger -- the lines land above the natural gaze line and read badly.
float g_fSubtitleX = -0.75f; // stock -0.95; larger = further right
float g_fSubtitleY = 0.68f;  // stock  0.84; smaller = further down
// Line pitch as a multiple of the CURRENT font's height, so the lines stay clear of each other at any font size
// (the stock 0.03 was a fixed NDC step tuned for one font, and overlapped as soon as the font grew).
float g_fSubtitleLineSpacing = 1.25f;
// The font set is NOT a four-step size ladder: 0 = 6x4, 1 = 8x6, 2 = 10x7, and 3 = warn_font -- the caution-panel
// typeface, with its own metrics meant for short all-caps labels. Picking 3 for flowing radio text gets you a much
// larger face AND its unrelated letter spacing. 2 is the largest real size; go past it with the scale below.
float g_fSeatTravel = 2.5f; // Artscout - 2026: seat height travel each way from neutral, in INCHES (SimSeatUp/SimSeatDown). The ACES II moves 5 in in total, i.e. 2.5 each way; raise it if you want more range to match your real sitting height in VR.
int g_nPilotBreathing = 1; // Artscout - 2026: pilot breathing in the mask (AirframeClass::CockpitSounds). 0 = off, 1 = only under G (fast from ~4 G, straining from ~6.5), 2 = calm breathing all the time as well.
int g_nSubtitleFont = 2;
// Continuous size on top of the chosen font: scales the glyph quads and the advance together, so letter spacing
// stays proportional. 1.0 = the font's native size.
float g_fSubtitleScale = 1.35f;
float g_fTerrainCullPad =
    0.18f; // Artscout - 2026: #78 -- how much WIDER than the drawn view the terrain chunk cull is, as a fraction of the field of view (0.18 = 18% wider). The amplification shader culls against the pose this frame's update ran with, but the headset displays at a later predicted time from a late-latched pose, so a head turn swings geometry in from the side that was never generated -- terrain popping in at the edge of vision while looking around. Costs some extra chunks (a wider box means more survive the cull); 0 = cull exactly to the drawn frustum, the old behaviour.
int g_nTerrainMorphPosts =
    10; // Artscout - 2026: #78 -- width, in posts, of the geomorph band at each LOD ring's outer edge. The ring box snaps to EVEN posts, so it jumps 2 posts at a time as the camera crosses a post; every post in this band then steps its blend weight by 2/width AT ONCE, which is a discrete height pop on a whole ring of ground. Wider = smaller step (gentler) but more of the fine ring dragged onto the coarse surface. 0 or 1 = morph off except the boundary row (still watertight) -- the bisect case for "is the stutter the morph?".
int g_nTerrainRingRadius =
    0; // Artscout - 2026: #78 -- force every LOD ring to this radius in posts instead of tracking GetAvailablePostRange(), which shrinks whenever a terrain block is still streaming and grows back when it lands, so the rings BREATHE frame to frame. 0 = auto (stock). The bisect case for "is the stutter the rings resizing?"; capped by the clipmap window either way.
bool g_bGpuProf = true; // see BoolOpts "GpuProf"
int g_nVrMsaaSamples = 0; // Artscout - 2026: MSAA sample count for the per-eye VR path: 0/1 = off (the old single-sample eye), 2/4/8 = that many, snapped down to what the GPU supports for FP16 colour + D32S8 depth. Needs the HDR scene (g_bToneMapGT7). 4 is the sensible start: ~0.5 GB of extra VRAM at 2720x2976 per eye. "VrMsaaSamples".
bool g_bTerrainCrackDebug = false; // see BoolOpts "TerrainCrackDebug"
bool g_bAlphaToCoverage = true; // see BoolOpts "AlphaToCoverage"
bool g_bTerrainNoCull = false; // see BoolOpts "TerrainNoCull"
float g_fBubbleScale = 1.0f; // see FloatOpts "BubbleScale"
float g_fFarPlaneKm = 85.34f; // Artscout - 2026: see FloatOpts "FarPlaneKm"
int g_nTerrainSeamFix =
    7; // (bit 2 / value 4 = the ring underlap: the coarser ring keeps a one-quad rim sunk under the finer ring, so a hairline gap between rings shows ground instead of sky. 7 = all three.) Artscout - 2026: ground tile seams. Bit 0 (1) = CLAMP addressing on the terrain sampler instead of WRAP (a tile-edge quad's uv overshoots 0..1 and WRAP blends in the tile's opposite edge). Bit 1 (2) = wrap-corrected pixel gradients, so the mip/aniso selection no longer spikes where one tile ends and the next begins. 3 = both (default), 0 = the old behaviour. Bit 0 is read when the renderer starts (restart to change).
int g_nBillboardMode =
    1; // Artscout - 2026: how the 2D engine orients billboard quads (clouds, smoke, particle sprites). The stock basis is ONE matrix per frame -- RotY(pitch) * RotZ(yaw) from Euler angles pulled back out of the camera matrix -- so every sprite in the scene is aimed at the middle of the view rather than at you, and the Euler pair is singular looking straight up, where the extracted yaw swings wildly and spins every sprite with it. Both errors scale with field of view, which is why they read as a 90s sprite wobble in a headset and as nothing much on a monitor. 1 = per-quad basis (aimed down the ray to each quad, so head rotation cannot enter it) for callers that ask -- today the cumulus clouds. 2 = per-quad for EVERY billboard, which also covers smoke trails and particle effects but can kink a smoke ribbon drawn close to the camera, since adjacent segments no longer share one basis. 0 = stock.
bool g_bShowFpsOnStart =
    false; // Artscout - 2026: start every mission with the frame-rate counter already up, instead of reaching for the toggle key each time. It is the same counter that key drives (ShowFrameRate), so the key still turns it off again mid-flight; this only sets where it starts. In VR it draws as its own head-locked composition layer, placed by the four knobs below. "ShowFpsOnStart".
float g_fVrFpsQuadX =
    0.0f; // Artscout - 2026: VR frame-rate quad, metres right of straight ahead.
float g_fVrFpsQuadY =
    0.30f; // Artscout - 2026: VR frame-rate quad, metres above straight ahead.
float g_fVrFpsQuadDist =
    1.4f; // Artscout - 2026: VR frame-rate quad, metres in front of the head. The quad is head-locked, so moving it nearer or further ALSO changes how big it looks and how much your eyes have to converge on it -- change the size knob instead unless you mean to move it in depth.
float g_fVrFpsQuadSize =
    0.33f; // Artscout - 2026: VR frame-rate quad height in metres at the distance above, so really an angular size (0.33 m at 1.4 m subtends ~13 deg). Width follows from the texture aspect. Smaller reads as less intrusive in the headset but turns to mush in a downscaled capture, which is the one job the counter has.
bool g_bCampaignAddMission =
    true; // Artscout - 2026: offer "Build package" when right-clicking in the CAMPAIGN, the way BMS does -- a submenu of the squadrons that could actually fly a mission against what you clicked, nearest first, with a two- or four-ship choice. Clicking one files the package there and then. This does NOT use the Tactical Engagement editor's windows: an earlier attempt simply un-hid the stock Add Flight / Add Package items, and those call tactical_add_package, which looks up PACKAGE_WIN and TAC_FLIGHT_WIN from te_scf.lst -- windows the campaign screen (cp_scf.lst) never loads, so the items came up and did nothing. The builder here talks to the campaign directly (campmenu.cpp), and the stock items are now kept hidden. (The reason those items did nothing turned out to be broader than the campaign: nothing in the source loads PACKAGE_WIN on ANY screen -- see CampaignPackageWindow.) Which squadrons are offered is the engine's own judgement, not a new rule: GetMissionFromTarget returns the role an airframe can bring against a target and 0 when it can bring none. Whether the sortie is flyable is left to BuildMission, the same call the TE editor makes, and its refusal is reported. The request carries REQF_TE_MISSION, so how a hand-built package sits alongside a running ATO is the part still worth watching. 0 hides the item. "CampaignAddMission".
bool g_bHudCanopyOcclude =
    true; // Artscout - 2026: let cockpit structure in front of the combiner -- the canopy bow, the rail -- occlude the HUD symbology, instead of the symbology drawing straight over it. The aperture stencil already clips the HUD to the combiner SHAPE, but a stencil cannot know what is standing between your eye and the glass, which is why sliding right in the seat used to paint the HUD over the frame. Needs the symbology depth-tested at the GLASS depth rather than the infinity its collimated projection implies -- see VirtualDisplay::DrawRttQuad. 0 = the old draw-over-everything behaviour. "HudCanopyOcclude".
bool g_bCampMapFromTerrain =
    true; // Artscout - 2026: draw the campaign map from the theater's OWN terrain instead of the painted bitmap. Every terrain post carries a colour index and TMap::ColorTable resolves it, so the map can be built at the theater's real post spacing -- finer than the shipped 2 px/km art, so zooming in reveals actual ground rather than magnified pixels. Falls back to the painted map if the terrain files cannot be read. "CampMapFromTerrain".
int g_nCampMapTerrainLod =
    0; // Artscout - 2026: which terrain LOD builds that map. 0 = finest (Korea: ~820 ft/post, roughly 4x the shipped map's linear resolution, ~17 MB of image plus the same again for the overlay buffer). 1 halves each axis and quarters the memory, 2 again, and so on. Raise this if the map screen feels heavy or the build at first open takes too long.
bool g_bCampMapFlipNS =
    true; // Artscout - 2026: flip the generated map north-south. Which way the terrain post grid runs against the map's north-up convention is the one thing that could not be settled by reading the code, so it is switchable -- if the generated map comes out mirrored, this is the line to change rather than a rebuild.
bool g_bCampMapFlipEW =
    false; // Artscout - 2026: the same, east-west.
bool g_bCampMapDetail =
    true; // Artscout - 2026: past a certain zoom, draw the visible patch of campaign map out of the GROUND TILES the sim flies over instead of magnifying the one-pixel-per-post base map. Every post names a texID, four posts across share one, and the tile behind it is 256x256 DXT1 -- 12.8 ft per pixel against the base map's 820, which is sixty-four times the linear detail and is already on disk. The tiles are quantised into the theater's own TMap::ColorTable (the same table the base map is painted with, so the cost is a mean RGB error of about 9.6 out of 441) which keeps the whole 8-bit overlay pipeline working: the Logistics layers and the FLOT line tint detail pixels exactly as they tint base ones. This is a stand-in for what gets blitted, NOT a different map -- MapRect_, the zoom clamps, FEET_PER_PIXEL and every icon position stay in whole-theater base-map pixels. Needs CampMapFromTerrain; over the painted map the indices would mean other colours. 0 = the old magnified-post behaviour. "CampMapDetail".
int g_nCampMapDetailTiles =
    192; // Artscout - 2026: how many decoded ground tiles the detail layer keeps resident, at 64 KB each (192 = 12 MB). Tile reuse across a theater is extreme -- one tile is 49% of Korea's ground and the top two hundred cover 95% -- so a pool this size almost never evicts something about to be asked for again. Raise it if panning around a busy area stutters; lower it to save memory.
bool g_bCampMapTileColors =
    true; // Artscout - 2026: colour each pixel of the campaign map from the GROUND TILE that post sits on, instead of from the post's colour byte. That byte exists for untextured far terrain and describes a theater badly: over water it is not populated at all (0 on 99.9% of sea posts, and ColorTable[0] is pure white, so half of Korea was a flat white field), and over land it is no better -- Israel's desert carries bytes that land on the temperate colour table's greens, so the Negev and the Sinai came out grass-coloured. Averaging the tile puts the base map in exactly the colour the detail layer resolves to for the same ground, so nothing changes hue as you zoom across the detail threshold. Costs one pass over each referenced tile's block headers when the map is first built (about 1,500 tiles for Israel). 0 = paint the post colour byte, as before. "CampMapTileColors".
bool g_bLogCampMapDetail =
    false; // Artscout - 2026: log one line per campaign map detail rebuild to FFDebug.log -- the source and destination rects, the subdivision chosen, the resulting feet per pixel, and how many tiles failed to load. tileMisses above zero means tiles are missing or are not DXT1, and those cells fall back to flat colour. "LogCampMapDetail".
bool g_bLogJfs =
    false; // Artscout - 2026: log every JFS switch press to FFDebug.log -- the throttle position, the accumulator charge, the fuel, and the resulting JfsStart flag. SimJfsStart refuses silently when the throttle is off idle, and JfsEngineStart refuses silently when the accumulator is below 90 percent or there is no fuel. The 3D button dispatch plays the click sound before any of that is evaluated, so from the cockpit a refused start is indistinguishable from a dead switch. This says which it was. "LogJfs".
bool g_bLogAssign =
    false; // Artscout - 2026: trace the Controllers button-assignment dialog to FFDebug.log -- which device it locked onto when it opened, how many buttons the input layer reports per device and how many read as pressed, what autodetect or the dropdown staged, and whether OK actually committed the binding (with a read-back). Every stage of that dialog is silent, so "Assign does nothing" otherwise gives no way to tell a wrong device from a dead poll from a failed commit. "LogAssign".
bool g_bLogMenuTextures =
    false; // Artscout - 2026: log what the texture lookup returns while a MENU 3D viewer is drawing (tactical reference, loadout, recon), to FFDebug.log. The models in those screens have never been textured under D3D12 and three rounds of reading the code did not settle why, so this asks the running game instead. Each line is one surface: the bank index the BSP asked for, the handle the bank returned, and the GPU texture behind it -- which of those three is zero says whether the geometry is not requesting a texture, the bank has not loaded it, or it was loaded but never uploaded. Capped per viewer open, and off by default because it sits in the per-surface path. "LogMenuTextures".
bool g_bLogMenuViewer =
    false; // Artscout - 2026: log the MENU 3D viewer's framing to FFDebug.log -- the loadout aircraft and tactical reference screens render into a screen-sized off-screen RTT (C_3dViewer::Init3d) and are visibly mis-framed (cropped top, or shoved into a corner), but static reading did not settle whether that is the client rect, the FOV/aspect correction, or the camera distance/angle. Logs, once per Viewport() call: the window's client rect in pixels and its aspect ratio, sw/sh (the full-screen resolution used to convert it to NDC), and the resulting l/t/r/b; and once per PositionCamera() call: Distance/Heading/Pitch, the object's Radius(), and the resulting camera delta. "LogMenuViewer".
float g_fMenuModelDetail =
    4.0f; // Artscout - 2026: object detail for the MENU 3D model viewer -- tactical reference and the loadout aircraft. It used to inherit PlayerOptions.ObjectDetailLevel(), which is a performance compromise for a sky full of aircraft and makes no sense for one static model on a menu. Higher is finer: Render3D::SetObjectDetail scales the LOD bias, StateStackClass halves it into LODBiasInv, and LODRange = range * LODBiasInv -- so a bigger number makes the model read as CLOSER and the BSP picks a finer LOD. 1.0 restores the old behaviour of following the sim setting; below 1 will make it coarser. Recon is untouched -- that is a whole streamed scene, not one model. "MenuModelDetail".
bool g_bReconRtt =
    true; // Artscout - 2026: render the RECON terrain into an off-screen RTT and read it back into the menu 2D surface, the same route the tactical-reference and loadout models take. The alternative -- drawing to the back buffer and compositing the 2D over it with black keyed out -- leaves the recon pane showing whatever the 2D surface already had there, because UI95 only repaints what changed. An earlier attempt at this crashed; the RTT had no depth buffer then, which for a full terrain scene is a far bigger problem than for one aircraft, and that has since been fixed. Set 0 to go back to the back-buffer path if it crashes again -- FFCrash.log will name the frame. "ReconRtt".
int g_nSupplyMapThreshold =
    0; // Artscout - 2026: how much traffic a road node must carry before the campaign RECORDS it (SupplyUnits, supply.cpp). Stock is 5, and that is why the supply overlay shows a couple of isolated rings instead of a route: SendSupply deposits only a TENTH of what passes at each node, so a segment needs roughly fifty units of supply crossing it in one tick to clear 5, which only the heaviest junctions ever do. The value is display-only -- nothing in the sim reads obj_data.supply back -- so lowering it costs some dirty-data messages and shows the whole chain. The AI's interdiction requests keep the original 5 regardless; that gate is gameplay and is not touched. 5 restores stock exactly. "SupplyMapThreshold".
bool g_bLogCampProducers =
    false; // Artscout - 2026: log a one-off census of everything ProduceSupplies treats as a producer -- count, total DataRate and total status per objective type -- to FFDebug.log when the Production overlay is built. Answers "do storage depots actually contribute supply?" from the theater's own class table rather than by reading the loop that mentions them. "LogCampProducers".
bool g_bCampaignPackageWindow =
    true; // Artscout - 2026: load art\taceng\package.scf (PACKAGE_WIN) and the FF4 window skin it needs into the CAMPAIGN screen. Neither has ever been loaded by anything: package.scf is named only by art\tenew_scf.lst, which appears nowhere in this source tree, and the skin it draws with (WIN_PACKAGE and the rest of "FF4 UI version 0.3") lives only in art\uiskin\ff4\win_all.idx/.rsc, which no image list names. So FindWindow(PACKAGE_WIN) returned NULL on every screen including Tactical Engagement, which is the real reason the stock Add Package item never did anything anywhere. Needs cp_uiskin.lst and cp_pkg_scf.lst in art\; without them the parser skips the load and the window stays absent, exactly as before. 0 to skip the load. "CampaignPackageWindow".
bool g_bCampFlotLine =
    false; // Artscout - 2026: whether the campaign map starts with the forward line of own troops drawn. The menu row (map right-click -> FLOT line) is always there either way; this is only the state it starts in. Off by default because the map is busy enough on opening and the front is usually obvious from the unit icons -- switch it on when you want the line itself. The data has always been there and live: RebuildFLOTList (camplib/camplist.cpp) takes the midpoint of every link between two frontline objectives on opposing teams and thins them to 30 km apart. It had only ever been read for distance-to-front arithmetic, and only ever been built as the player entered a vehicle, so the overlay rebuilds it before drawing. Note the list is sorted along one axis (FLOTSortDirection picks x or y) and RebuildFLOTList warns in its own comment that this looks wrong where a front doubles back on itself. Korea runs east-west and traces correctly. "CampFlotLine".
bool g_bCampaignPackageTakeoffLock =
    true; // Artscout - 2026: open the campaign's Add Package window pinned to TAKEOFF rather than to TIME ON TARGET. Both locks start off in package.scf and SetupPackageControls then turns the TOT one on, so the window has always opened demanding the flight be over the target at exactly the displayed second -- TYPE_EQ, the tightest request the planner takes, and the reason hand-built packages come back "no aircraft free" so often. It also means the Status dropdown does nothing, because tactical_make_flight consults gPackageTOT first and never reaches start_at. Locking takeoff instead asks for "airborne by then", which is what you want in a running campaign; the Tactical Engagement editor is untouched either way, since a scripted time on target is exactly what it is for. 0 restores the stock behaviour here too. "CampaignPackageTakeoffLock".
bool g_bLogCampMenu =
    false; // Artscout - 2026: log what the "Build package" submenu decided, every time a campaign popup opens -- which menu, what was right-clicked, how many squadrons the theater offered and why the rest were dropped, and whether the parent item ended up enabled. The item is a submenu, so a disabled parent and a parent nobody thought to hover over look identical from the outside, and the candidate filter is three separate rejections (wrong team, no airframes, no role against this target) that all end in the same silence. "LogCampMenu".
bool g_bCampMapIconHealth =
    true; // Artscout - 2026: objective icons on the campaign map darken with damage (status 100 = as drawn, 0 = CampMapIconMin brightness), so a flattened target reads at a glance without switching the damage overlay on. 0 = stock icons.
bool g_bNavalMoveFix = true; // Artscout - 2026: a ship steers from where it is each step of a move, so it follows its route and stops at waypoints (stock: steered from its start-of-tick position, overshooting turns across coasts). "NavalMoveFix".
bool g_bNavalSeaMask = false; // Artscout - 2026 (OFF until ships also stop parking on 3D land -- campsim: ship-hours on 3D land 200 -> 255 with it on): ships treat cover-grid water that the 3D terrain shows as land (<theater>.SEA) as land. 0 = stock. "NavalSeaMask".
bool g_bCampMapNeutralShips = true; // Artscout - 2026: ships of a team we are not at war with (e.g. Russia's fleet before it joins) show on the campaign map without being spotted. 0 = stock (invisible). "CampMapNeutralShips".
bool g_bCampMapShipGhosts =
    true; // Artscout - 2026: an enemy ship you spotted and then lost does not vanish from the campaign map: it stays at its LAST KNOWN position as a dimmed icon (tooltip says so) until you spot it again, and is dropped only when it is destroyed. Stock hid every movable enemy unit the moment its spotted timer lapsed, so ships popped out of existence at sea. The ghost never moves and shows nothing the player has not seen. 0 = stock. "CampMapShipGhosts".
bool g_bCampMapShipWrecks =
    true; // Artscout - 2026: a destroyed ship stays on the campaign map as a dark wreck marker where it went down (only if you could see it), instead of its icon being deleted. The marker is inert -- not clickable, no tooltip -- and lasts until the map is rebuilt. 0 = stock. "CampMapShipWrecks".
float g_fCampMapGhostBright =
    0.30f; // Artscout - 2026: brightness of a last-known-position ship icon (1 = full, 0 = black). "CampMapGhostBright".
float g_fCampMapIconMin =
    0.35f; // Artscout - 2026: brightness of a 0%-status objective icon (1 = never darkens). Linear in status between this and 1.
bool g_bCampRailLines =
    true; // Artscout - 2026: the campaign map draws the railway routes from the theater's rail.txt (map right-click -> Rail lines). A toggle like the FLOT: it composites over whichever layer is live. Nothing is drawn if the theater has no rail.txt. This is the state it starts in; the menu row is always there. "CampRailLines".
bool g_bRailMapAllTrains =
    false; // Artscout - 2026: test aid -- the Rail lines layer marks every running train, not only your own side's. Enemy trains otherwise appear only once spotted, as an ordinary Supply battalion icon. "RailMapAllTrains".
bool g_bRailTrains =
    false; // Artscout - 2026: run trains on the rail routes in the theater's terrain folder (rail.txt, from tools/campaign-editor/osm_rail.py). Each configured route gets one Supply battalion flagged as a train (U_TRAIN) that shuttles between a friendly supply hub and a point short of the front; it can be spotted, bombed and killed like any ground unit, and another comes after RailRespawnHours. Off by default because the trains are real units and are written into saves. "RailTrains".
char g_strRailTrainLines[0x100] =
    ""; // Artscout - 2026: which routes get a train, comma-separated name prefixes, case-insensitive ("Pyongbu Line,Gyeongbu"). Empty = "Pyongbu" (Pyongyang to Kaesong, the North's supply line to the DMZ). "RailTrainLines".
int g_nRailTrainSpeed = 50; // Artscout - 2026: train speed, km/h. "RailTrainSpeed".
int g_nRailTrainDwell = 20; // Artscout - 2026: minutes a train waits at each end (loading at the hub, unloading at the front). "RailTrainDwell".
int g_nRailFrontStandoff = 10; // Artscout - 2026: how far short of hostile ground a train turns round, km. "RailFrontStandoff".
int g_nRailRunKm = 160; // Artscout - 2026: longest run from hub to front, km; the hub is the furthest friendly supply source within it. "RailRunKm".
int g_nRailRespawnHours = 12; // Artscout - 2026: campaign hours before a destroyed train is replaced. "RailRespawnHours".
int g_nRailTrainLoad = 120; // Artscout - 2026: supply and fuel a full train delivers per arrival at the railhead, in the units GetUnitSupplyNeed counts (a 30-vehicle battalion at 40% supply is short 18). Drawn from the team's national pools, scaled by the train's surviving cars, 2% lost in transit; handed to its own side's battalions within RailRailheadKm of the forward terminus, nearest first. 0 = trains carry nothing. "RailTrainLoad".
int g_nRailRailheadKm = 25; // Artscout - 2026: how far from the forward terminus a battalion can be and still draw from an arriving train, km. "RailRailheadKm".
bool g_bRailBridgeCuts =
    true; // Artscout - 2026: a dropped bridge cuts the railway. Each OSM rail bridge of RailBridgeMinM or longer is bound to the nearest bridge objective within RailBridgeBindKm (Korea has no rail bridges of its own), and is down while that objective is at 0% or has any destroyed feature. A train keeps to its own side; with no enemy beyond, the broken bridge becomes its forward terminus; cut off from every hub, it carries nothing. Repair reopens the line on its own. "RailBridgeCuts".
bool g_bRailBridgeObjs = false; // Artscout - 2026: a rail bridge of RailBridgeMinM or longer with no bridge objective within RailBridgeBindKm gets an objective of its own at load, copied from the theater's bridge class that lies most nearly along the track, so it can be struck and cut the line. Not linked into the road net; its owner follows the nearest objective; its damage is kept in the save beside the objective deltas. "RailBridgeObjs".
int g_nRailBridgeBindKm = 2; // Artscout - 2026: how far a bridge objective may be from the middle of a rail bridge and still stand for it, km. "RailBridgeBindKm".
int g_nRailBridgeMinM = 80; // Artscout - 2026: shortest OSM rail bridge that counts as a river crossing, metres; shorter ones (culverts, overpasses) are ignored. "RailBridgeMinM".
bool g_bRailTrack =
    false; // Artscout - 2026: draw the railway track in 3D (sim/otwdrive/drawrail.cpp) -- a plain-colour ballast strip with two rails, following the ground, on the rail.txt routes within RailTrackRangeKm of the camera. Pilot (RAIL.md, "Drawing the track in 3D"): off by default until it has been seen not to flicker against the terrain. "RailTrack".
bool g_bRailTrackLog =
    false; // Artscout - 2026: every 10 s, log how many track pieces were drawn and how far the exact ground lookup the strip uses is from the approximate one, for chasing flicker. "RailTrackLog".
int g_nRailTrackRangeKm = 8; // Artscout - 2026: how far from the camera the track strip is drawn, km (1..30). "RailTrackRangeKm".
bool g_bRailTroops =
    true; // Artscout - 2026: battalions may ride the railway (railnet.cpp, RAIL.md "Troop trains"). When a battalion with a new destination is about to plan its road march, it boards instead if a friendly line runs from within RailTroopWalkKm of it to within RailTroopWalkKm of the destination and the journey (walk to the line, entrain, ride, change lines, detrain) beats the road by RailTroopSavePct. Needs RailTrains (the rail master switch). "RailTroops".
int g_nRailTroopMinKm = 40; // Artscout - 2026: trips shorter than this (straight line, km) always march. "RailTroopMinKm".
int g_nRailTroopRoadKph = 9; // Artscout - 2026: the road march speed the decision assumes, km/h, on a road 1.3x the straight line. 9 is the median speed of moving China/DPRK battalions in campsim (Escalation save, 6 seeds). "RailTroopRoadKph".
int g_nRailTroopWalkKm = 10; // Artscout - 2026: farthest a battalion walks to a line, and from the line to its destination, km. "RailTroopWalkKm".
int g_nRailTroopLoadMin = 45; // Artscout - 2026: minutes to entrain, and again to detrain. "RailTroopLoadMin".
int g_nRailCutTransloadH = 0; // Artscout - 2026: a freight train whose line is cut at a dropped bridge, with friendly track beyond it, unloads at the bridge and its load goes on by truck: it reaches the battalions at the railhead beyond the bridge this many hours later, RailCutTransloadPct of it. 0 = off (the railhead is the bridge, and nothing goes beyond it). "RailCutTransloadH".
int g_nRailCutTransloadPct = 50; // Artscout - 2026: share of a trainload that crosses a cut by truck. "RailCutTransloadPct".
int g_nRailTrackDetrainMin = 0; // Artscout - 2026: minutes for a troop train stopped short (a bridge dropped or the line turned hostile ahead) to detrain on open track, held where it stopped; 0 = RailTroopLoadMin, as at a station. "RailTrackDetrainMin".
int g_nRailTroopTransferMin = 30; // Artscout - 2026: minutes to change lines at a junction. "RailTroopTransferMin".
int g_nRailTroopSavePct = 25; // Artscout - 2026: the rail journey must take at least this much less time than the road march, percent. "RailTroopSavePct".
int g_nRailTroopStandoffKm = 20; // Artscout - 2026: troops only detrain where no enemy-held track is within this many km along the line (supply trains use RailFrontStandoff). At 10, 60 of 82 rides per campsim run ended in contact at the stop. "RailTroopStandoffKm".
int g_nRailTroopContactKm = 5; // Artscout - 2026: a riding battalion gets off when its ground target is this close, km. Farther targets (it picks them at detection range, median 40 km in campsim) do not stop the train. "RailTroopContactKm".
int g_nRailTroopTrains = 6; // Artscout - 2026: troop trains per side running at once (one battalion each); with all in use, battalions march. "RailTroopTrains".
bool g_bRailHomeOnly =
    true; // Artscout - 2026: troop trains only run on track whose original owner is a friend (RailHomeOnly): a side cannot ride the other side's railway even where it has captured the ground. Off = any track the nearest objective of which is not hostile now. "RailHomeOnly".
bool g_bRailWave =
    false; // Artscout - 2026: when a country in RailWaveCountries is at war, its battalions far from the front go there by rail (railnet.cpp "rail mobilisation"): each hour, as many as there are free wave trains are ordered -- and held, like a player order -- to a friendly objective near a safe railhead RailWaveFrontMinKm..RailWaveFrontMaxKm behind the front, and ride. Off by default; the Rail China Wave mod turns it on (config\mods). "RailWave".
char g_strRailWaveCountries[0x100] = "5"; // Artscout - 2026: countries that mobilise by rail, comma-separated country numbers (5 PRC, 4 CIS). "RailWaveCountries".
int g_nRailWaveTrains = 12; // Artscout - 2026: mobilisation trains per side at once, on top of RailTroopTrains; one battalion each. "RailWaveTrains".
int g_nRailWaveFarKm = 80; // Artscout - 2026: only battalions farther than this from the nearest enemy objective are mobilised, km. "RailWaveFarKm".
int g_nRailWaveFrontMinKm = 20; // Artscout - 2026: nearest a mobilisation railhead objective may be to the enemy, km. "RailWaveFrontMinKm".
int g_nRailWaveFrontMaxKm = 60; // Artscout - 2026: farthest a mobilisation railhead objective may be from the enemy, km. "RailWaveFrontMaxKm".
int g_nCloudDepthAlpha = 60; // Artscout - 2026: texture alpha, in percent, at which a cumulus puff also writes depth (a second, colour-masked pass in the D3D12 renderer). The puffs are DX2D quads, which never wrote depth, so everything drawn after them showed through: the GPU particles (see ParticlesLast) and, in an external view, your own aircraft (drawn in a later flush). The dense core now occludes them; the soft edge below this alpha still only blends. Objects drawn before the clouds -- other aircraft, ground -- are unaffected: they already sat behind a ~90% opaque puff. 0 = off. "CloudDepthAlpha".
bool g_bParticlesLast =
    true; // Artscout - 2026: draw the GPU particles (dust, smoke columns, explosions) after the DX2D world quads -- the cumulus puffs, smoke trails and the rail strip -- instead of partway through the scene. Neither writes depth, so whichever draws last paints over the other: with the particles first, a cloud behind a dust plume drew over it. Costs the rarer case, a puff between the eye and the plume. 0 = the old order. "ParticlesLast".
int g_nPathDamageCost =
    100; // Artscout - 2026: damage feeds ground ROUTE cost (GetObjectiveMovementCost, path.cpp). Link costs are baked from terrain at campaign build, so a half-dropped bridge or cratered road junction was as cheap to plan through as an intact one; only a 0% bridge was blocked. At 100, entering a damaged road/junction/rail node costs up to x2 and a damaged bridge up to x4, scaling linearly with objective status (repair re-opens it on its own); capped below "impassable". The planner-side twin of SupplyInterdiction. 0 = stock. "PathDamageCost".
int g_nSupplyInterdiction =
    100; // Artscout - 2026: how much a DAMAGED road or bridge costs the supply run crossing it, as a percentage of the built-in curve (SendSupply, supply.cpp). Stock is a flat 2% per hop whether the bridge is standing or in the river, which leaves the campaign generating AMIS_INT and AMIS_INTSTRIKE sorties against a mechanism that was never wired up. At 100 a wrecked bridge costs the convoy half of what is crossing it and a cratered road about a sixth; both scale linearly with the objective status, so repair re-opens the route on its own. Above 100 for harsher interdiction -- the per-node loss is clamped at 95% so a closed route starves a front rather than erasing a convoy outright. 0 restores stock exactly. "SupplyInterdiction".
bool g_bVrWindowsCursor =
    true; // Artscout - 2026: draw a copy of the LIVE Windows cursor (captured from the OS shape) instead of the theater's cursor bitmap. The OS never composites its cursor into the headset, so VR showed the crosshair; 0 = keep the old bitmap.
bool g_bTerrainMeshCull =
    false; // Artscout - 2026: #78 -- back-face cull the mesh-shader terrain. OFF until the winding is confirmed on a live scene (a wrong guess hides the ground entirely); the PSO reads this at creation, so restart after changing it.
bool g_bSensorSceneD3D12 =
    true; // Artscout - 2026: #DX12 A5 -- render the TGP/Maverick/LANTIRN sensor 3D scene (terrain+objects) into the RTT atlas under D3D12. ON: with the #91 terrain batch (per-SRV DrawTerrainMesh) + the sensor radius cap (32 posts) the sensor no longer floods the command list -> no DEVICE_HUNG (confirmed: Maverick picture renders, driver alive). Was OFF (symbology only) while the terrain path was per-chunk. Set 0 to fall back to symbology-only if a specific sensor view ever hangs.
// Artscout - 2026: #78 -- GPU terrain LOD-seam mode. TRUE = single-layer "connector" tiling (the DX7 approach):
// each LOD occupies an EXACT integer post ring, its outer edge decimated onto the coarse (LOD+1) posts via the
// geomorph, so fine and coarse meet on ONE shared surface -> no LOD-overlap double-layer -> no z-fight -> no
// edge shimmer, and the decimated edge closes the T-junction crack. FALSE = the legacy overlap+depth-push path
// (kept for A/B; it shimmers by construction). Toggle live via FFViper.cfg "TerrainConnectors".
bool g_bTerrainConnectors = true;
// Artscout - 2026: #78 GPU-terrain DEPTH bias (pushes terrain BACK in the depth buffer so coplanar objects --
// the flat airbase/runway platform -- win the depth test instead of being "eaten" by the terrain at grazing
// angles). SlopeBias is the key one: it scales with the per-pixel depth slope, so it only acts at grazing
// (exactly the "look up on the runway" case) and is ~0 head-on / on open terrain. Const is a flat add. Both are
// ADDED on top of the per-LOD seam bias (finer LOD still wins the seam). Tune live, then bake. Too much ->
// distant terrain can sink behind the horizon; too little -> runway still eaten. "GpuTerrainSlopeBias/DepthBias".
float g_fGpuTerrainSlopeBias =
    4.0f; // Artscout - 2026: default 4 -- reversed-Z slope-scaled bias on the DX12 terrain PSO (bias==2) so grazing-angle terrain sinks below coplanar objects/runway and stops the see-through z-fight. Override via cfg.
float g_fGpuTerrainDepthBias =
    0.0f; // reversed-Z: 0 base terrain bias (was 3000 for standard-Z D24). Object rasterizer (+bias toward camera) keeps ground objects above the terrain.
// Artscout - 2026 (VR HUD 3D glass): clip the collimated HUD to the combiner aperture (depthTest -- the
// cockpit structure nearer than the glass occludes the symbology, so it no longer shows "everywhere").
// Default ON; set 0 if depth z-fighting looks worse than the bleed. FFViper.cfg "Hud3DGlassClip".
bool g_bHud3DGlassClip = true;

// Artscout - 2026: in WINDOWED mode, confine the mouse cursor to the game window (ClipCursor) so it can't
// slide out onto the desktop / a second monitor while flying. Released automatically on focus loss (Alt-
// Tab). Default ON. FFViper.cfg "ClipCursorWindowed".
bool g_bClipCursorWindowed = true;

// Artscout - 2026 (VR #61 RWR): forward push (in the x10.35 RTT-canvas space) of the RWR symbology canvas
// so it sits ON the physical RWR scope instead of floating in front of it. The 3Dckpit.dat RWR canvas
// depth doesn't match the BSP scope; positive values move the symbology deeper (away from the eye). Tune
// in the headset, then bake the right value here. FFViper.cfg "VrRwrFwd".
float g_fVrRwrFwd =
    1.4f; // Artscout - 2026 (VR): baked -- RWR symbology sits on the scope at 1.4
// Artscout - 2026 (VR): cannon tracer streak-length multiplier (of velocity*frameTime). The flat path uses
// the long #31 "DCS-style" streak (g_fTracerStreak 2.5); in VR's wide FOV + stereo depth that long streak
// reads as a giant laser beam, so VR uses a much shorter streak. FFViper.cfg "TracerStreak" / "VrTracerStreak".
float g_fTracerStreak = 2.5f;
float g_fVrTracerStreak =
    1.0f; // Artscout - 2026 (VR): middle streak length (between the short 0.5 and the long flat 2.5)
// Artscout - 2026 (VR): cannon tracer brightness multiplier in the headset only (flat path untouched). Tracers
// were either the bright glow-quad or, once foveation settled, a dim point/line; this holds them at a single
// MIDDLE brightness. FFViper.cfg "VrTracerBright" (0..1).
float g_fVrTracerBright = 0.6f;
// Artscout - 2026 (VR): radio/comms (AWACS/Tower) + exit menu are centered on screen and scaled by this factor
// in the headset so they sit in one consistent place instead of the data-driven flat-screen corner. <1 shrinks.
// FFViper.cfg "VrMenuScale". Flat path is unaffected.
// Bumped 0.7 -> 1.05 (1.5x): the menu read as too small in the headset.
float g_fVrMenuScale = 1.05f;
bool g_bAllHaveIFF = false; // Cobra - Give all a/c IFF interrogator
bool g_bAnimPilotHead = true; // Cobra - Animate the pilot's head
float g_fPilotActInterval =
    0.5f; // Cobra - Pilot animation act interval (minutes)
float g_fPilotHeadMoveRate =
    50.0f; // Cobra - Pilot animation head move rate (deg/sec)
bool g_bUseRC135 =
    false; // Cobra = FRB - Use the RC-135 for ELINT (radar) ID'ing
bool g_bFFDBC = false; // FF DB Control
bool g_bCATIIIDefault = false;
bool g_bRealisticAvionics =
    true; // M.N. now changed by UI, Avionics "Realistic" = true, "Enhanced" = false
bool g_bIFlyMirage = false; //MI support for a possible new mirage
bool g_bNoMFDsIn1View = false;
bool g_bGreyScaleMFD = false;
bool g_bGreyMFD = true;
bool g_bIFF = true; //Cobra 11/20/04
bool g_bINS = true;
bool g_bNoRPMOnHud = true;
bool g_bNoPadlockBoxes =
    false; //MI 18/01/02 removes the box around padlocked objects
bool g_bFallingHeadingTape =
    false; //28/02/02 let's the heading tape fall off of the hud, for those who want it.
bool g_bTFRFixes = true;
bool g_bCalibrateTFR_PitchCtrl = false;
bool g_bLantDebug = false;
bool g_bNewPitchLadder = true;
float g_fGroundImpactMod = 0.0F; // Grndfcc groundZ modification from S.G. / RP5
bool g_bAGRadarFixes = true;
float g_fGMTMinSpeed = 3.0F; // min Vt to be displayed on GMT radar
float g_fGMTMaxSpeed = 100.0F; // max Vt to be displayed on GMT radar
float g_fReconCameraHalfFOV = 8.4F;
float g_fReconCameraOffset = -8.0F;
float g_fBombTimeStep = 0.05F; //original 0.25F;
bool g_bBombNumLoopOnly = true;
float g_fHighDragGravFactor = 0.65F;
bool g_bTO_LDG_LightFix = true;
//MI
bool g_bNewFm = true; //me123 new flight model
bool g_bAIRefuelInComplexAF =
    false; // 2002-02-20 ADDED BY S.G. Test to see if the AI can refuel in complex AF

//M.N.
float g_fFormationBurnerDistance =
    10.0F; // M.N. 2001-10-29 - allow burner distance to lead when not in formation
//float g_fHitChanceAir = 3.5F; // Only added to test out the best value. 6 seems to high (CampLIB/unit.cpp)
//float g_fHitChanceGround = 2.0F; // moved into Falcon4.aii in campaign\save folder
bool g_bHiResUI = true; // false = 800x600, true = 1024x768
// Artscout - 2026: menu surface/window size (UI95_GetSurfaceSize). 0 = 1024x768; larger values give
// the menus more room. Also "-uisize WxH" on the command line. See UI-OVERHAUL.md.
int g_nUiWidth = 0; // -1 = fill the desktop work area
int g_nUiHeight = 0;
// Artscout - 2026 (VR UI): in a headset the menu layout is VrUiWidth x VrUiHeight (0 = follow UiWidth/
// UiHeight/UiScale), shown on a curved panel VrUiHeightDeg tall at VrUiRadius m; its width follows the
// aspect (1920x768 at 45 deg is ~120 deg round). VrUiCylinder 0 = the old flat quad.
// (2026-10-09: tried 1366x768 at 60 deg for "tiny" menus -- that complaint was the DESKTOP mirror window, and the
// bigger headset panel filled the whole field of view. Back to the original; VrUiHeightDeg is the size knob.)
int g_nVrUiWidth = 1920;
int g_nVrUiHeight = 768;
float g_fVrUiRadius = 2.0f;
float g_fVrUiHeightDeg = 45.0f;
bool g_bVrUiCylinder = true;
int g_nUiFilter = 1; // menu magnification filter (D3D12): 1 = sharp bilinear (crisp texels), 0 = plain bilinear
float g_fReconZoomRate = 6.0f; // recon zoom, % per unit of panner offset (-5..5) per tick; 0 = stock linear
float g_fUiScale = 1.0f; // menu magnification: the layout is UiWidth/UiScale wide, drawn UiScale times bigger; 0 = auto (layout 768 tall)
// Artscout - 2026: the flat-screen sim renders at the window's own size (windowed) or the monitor's
// (borderless), instead of DispWidth x DispHeight stretched to it. Not saved; VR is left alone.
// Off until it has been flown (UI-OVERHAUL.md).
bool g_bSimFitWindow = false;
bool g_bUiAdapt = true; // fit the stock layout to a larger surface (ui95/cadapt.cpp); 0 = stock rects
// Extra .scf files whose windows pin to the surface edges and fill it, on top of the built-in map
// screens (kEdgesFiles in ui95/cadapt.cpp: campaign, recon, TE). Base names, ';'-separated.
char g_strUiAdaptEdges[0x40] = "";
bool g_bAWACSFuel =
    false; // for debug, shows fuel of flight in UI when AWACSSupport = true
//bool g_bShowManeuverLabels = true; // for debug, shows currently performed BVR/WVR maneuver in SIM
bool g_bFullScreenNVG =
    true; // a NVG makes tunnel vision, but a pilot can turn around his head...
bool g_bLogUiErrors =
    true; // debug UI (#18: temporarily on -- the .scf parser log to ui95err.log)
bool g_bLoadoutSquadStoreResupply = true; // code checked bitand working
bool g_bDisplayTrees =
    false; // if true, loads falcon4tree.fed/ocd instead of falcon4.fed/ocd. If tree version not available, loads falcon4.fed/ocd
bool g_bRequestHelp = true; // enable RequestHelp in DLOGIC.cpp
bool g_bLightsKC135 = true; // once we have the KC-135 with director lights...
float g_fPadlockBreakDistance = 6.0F; // nm
bool g_bOldSamActivity = false; // for switching 3D sams also by 2D code
bool g_bFireOntheMove =
    false; // FR - SAMs can fire while moving (testing switch)
// better keyboard  control support
float g_fAFRudderRight = 1.5f;
float g_fAFRudderLeft = 1.5f;
float g_fAFThrottleDown = 0.03f;
float g_fAFThrottleUp = 0.03f;
float g_fAFAileronLeft = 6.0f;
float g_fAFAileronRight = 6.0f;
float g_fAFElevatorDown = 3.0f;
float g_fAFElevatorUp = 3.0f;
float g_frollStickOffset = 0.0f;
float g_fpitchStickOffset = 0.9f;
float g_frudderOffset = 0.9f;
bool g_bRollLinkedNWSRudder =
    true; // ASSOCIATOR 30/11/03: Controls whether the Rudder and NWS are linked to the roll input on the ground when you don't have a Rudder control device
bool g_bEnableGRCursorBullseye =
    false; // ASSOCIATOR 03/12/03: Enables Bullseye cursor in Ground Radar modes
// MD -- 20040808: disabling this one -- see comments on why in fccmain.cpp
bool g_bEnableFCCSubNavCycle =
    false; // ASSOCIATOR 04/12/03: Enables you to cycle the Nav steerpoint modes modes with the FCC submodes key
bool g_bDisableCommsBorder = false; // ASSO: disable the radio comms menu border
bool g_bEcmOnHud = false; // ASSO:
bool g_bBrakeOnHud = false; // ASSO:
bool g_bGearOnHud = false; // ASSO:

bool g_bAddACSizeVisual =
    true; // adds drawpointer radius value to eyeball GetSignature()
float g_fVisualNormalizeFactor = 40.0F; // 40.0F = F-16 drawpointer radius
//bool g_bShowFuelLabel = false; // for debugging fuel consumption in 3D replaced by label debug stuff
bool g_bHelosReloc = true; // A.S. relocate helo squadrons faster
bool g_bNewPadlock = true;
int g_nlookAroundWaterTiles = 2; // we've 2 tile bridges, so use "2" here
float g_fPullupTime =
    0.2f; // Cobra - pull up for 0.2 seconds before reevaluating
float g_fGALookAheadTime =
    10.f; // Cobra - Look ahead deltaX-deltaY times 10.f for higher ground to avoid
int g_nCriticalPullup =
    3; // Cobra - <= g_fGALookAheadTime tick full pStick pullup
float g_fAIMinWPAlt =
    200.0F; // Cobra - Minimum alt AI will fly at while flying WP Nav
float g_fAIMinAlt = 200.0F; // Cobra - Minimum alt AI will fly at
float g_fGApStickFac =
    0.25F; // Cobra - Smooth out Ground Avoidance pitch (pStick * g_fGApStickFac) g_fAIHarmMaxRange
float g_fAIHarmMaxRange = 50.0F; // Cobra - Limit AI Harm max firing range (NM).
float g_fAIJSOWMaxRange = 30.0F; // Cobra - Limit AI Harm max firing range (NM).
float g_fRocketPitchFactor =
    -0.5F; // Cobra - A/C fine pitch adjustment (deg) to correct rocket hit location
float g_fRocketPitchCorr =
    1.5F; // Cobra - A/C pitch correction (deg) to correct rocket hit location
float g_fAGFlyoutRange = 8.0F; // Cobra - Distance (NM) AI flyout after A2G pass
float g_fAGSlowFlyoutRange =
    4.0f; // Cobra - Distance (NM) slow-mover AI (e..g., A-10s) flyout after A2G pass
float g_fAGSlowMoverSpeed =
    270.0f; // Cobra - Max A2G attack speed (Knots) used to identify slow-movers (e..g., A-10s)
float g_fAIRefuelRange = 10.0F; // range to the tanker at which AI asks for fuel
bool g_bNewRefuelHelp = true; // 2002-02-28 more refuel help for the player
bool g_bOtherGroundCheck =
    false; // try the old algorithm together with the new pullup timer
bool g_bAIGloc = false; // turns on/off AI GLoc prediction
float g_fAIDropStoreLauncherRange =
    10.0F; // if launcher is outside 10 nm, don't drop stores
int g_nAirbaseCheck =
    30; // each x seconds check distance to closest airbase at bingo states, RTB at fumes
bool g_bUseTankerTrack = true; // tanker flies track box 60 * 25 nm
float g_fTankerRStick =
    0.2f; // RStick in wingmnvers.cpp in SimpleTrackTanker (to finetune turning rate)
float g_fTankerPStick =
    0.01f; // PStick in wingmnvers.cpp in SimpleTrackTanker (to finetune turning rate)
float g_fTankerTrackFactor =
    0.5f; // adds a distance in nm in front of the tanker track points if we need to start turn earlier
float g_fTankerHeadsupDistance =
    2.5f; // this is the distance to trackpoint when "Heads up, tanker is entering turn" is called out
float g_fTankerBackupDistance =
    3.0f; // this is the "backup turn distance" to keep the tanker from circling a trackpoint
float g_fHeadingStabilizeFactor =
    0.004f; // this is the heading difference to the trackpoint at which rStick is set to zero to stabalize the tanker in leveled flight
float g_fAIRefuelSpeed = 1.0f; // If we want to speed up AI refueling later
float g_fClimbRatio =
    0.3f; // Used in Camptask\Mission.cpp for fixing too steep climbs
float g_fNukeStrengthFactor =
    0.2f; // modifier for proximity damage (Bombmain.cpp)
float g_fNukeDamageMod =
    10000.0f; // range damage modifier in Bombmain.cpp for nukes
float g_fNukeDamageRadius =
    10.0f; // radius of proximity damage for objectives in nm
int g_nNoWPRefuelNeeded =
    2000; // amount of needed fuel which doesn't trigger tanker WP creation
bool g_bAddIngressWP = true; // add ingress waypoint if needed
bool g_bTankerWaypoints = true; // add tanker waypoints if needed
bool g_bPutAIToBoom =
    true; // hack: put AI sticking to the boom when close to it
float g_fWaypointBurnerDelta =
    700.0f; // burnerdelta for WaypointMode and WingyMode
int g_nSkipWaypointTime =
    30000; // time in milliseconds added to waypoint departure time at which flight switches to next waypoint
bool g_bLookCloserFix = true; // fixes look closer view through the cockpit
float g_fMavEXPLevel =
    3.0f; // Wombat778 9-28-03 Sets the Maverick EXP zoom level to 3 degrees
float g_fMavFOVLevel =
    6.0f; // Wombat778 9-28-03 Sets the Maverick FOV Zoom level to 6 degrees
bool g_bAnyWaypointTask =
    true; // Wombat778 9-27-03 allows selection of any task to any waypoint
bool g_bFFCenterFix =
    false; // Wombat778 9-29-03 causes FF sticks to retain standard constant centering force
bool g_bCockpitAutoScale =
    true; // Wombat778 10-06-03 allows the cockpit to auto scale
float g_fMouseLookSensitivity =
    0.5f; // Wombat778 10-08-03 Sets the new Mouselook sensitivity to level to 0.5 ( 1 was too fast)
bool g_b3DClickableCockpitDebug =
    false; // Wombat778 10-10-03 Sets debug mode to true for the clickable cockpit (shows button locations);
bool g_b3DRTTCockpitDebug =
    false; // Wombat778 10-10-03 Sets debug mode to true for the clickable cockpit (shows button locations);
bool g_b3DClickableCursorChange =
    true; // Wombat778 10-15-03 When enabled, causes the 3d cockpit mouse cursor to change color over a button. Perf impact.
bool g_bDEDSpacingFix =
    true; // Wombat778 12-12-2003 changed to true 10-17-03 Enables Aeyes DED Spacing fix for high resolutions
int g_nForceCockpitResolution =
    0; // Wombat778 4-02-04 Simplified method of forcing the cockpit resolution.  Just put in 640, 800, 1024, 1280 or 1600. 0 Disables
int g_n3DHeadPanRange =
    0; // Wombat778 2-21-04 split expandedheadrange into two separate variables 10-23-03 Increases the range of tilt in the 3d cockpit, and takes FOV into account
int g_n3DHeadTiltRange =
    1; // Wombat778 2-21-04 split expandedheadrange into two separate variables 10-23-03 Increases the range of tilt in the 3d cockpit, and takes FOV into account
bool g_bReconLatLong =
    true; // Wombat778 11-3-03 Displays the Latitude and Longitude in the recon view
bool g_bRatioHack =
    true; // Wombat778 11-4-03 Enables the 1.25 ratio black box (should always be enabled but added option in case of a 1280x1024 native pit)
bool g_bPrecisionWaypoints =
    false; // Wombat778 11-5-03 Allow waypoints to be placed with greater precision.  Needs testing, so disabled by default.
bool g_bSmallerBullseye =
    false; // Wombat778 11-12-03 Enable a smaller, more realistic bullseye.  May be too small at 1024 resolution, so defaults to off
bool g_bRealisticMavTime =
    false; // JPG 7 Dec 03 - Enables realistic Maverick missile gyro spool up time of 3 minutes instead of 5 seconds
bool g_bnewAMRAAMdlz =
    false; // JPG 3 Apr 03 - Enables the new AMRAAM DLZ w/ Raero, Ropt, RPI, Fpole/Apole, etc
bool g_bMLUM2TAinHUD =
    false; // JPG 4 Oct 04 - Enables the MLU M2 tape feature of showing the (valid Air-to-air) target's altitude in the HUD (in the previous ALOW field below the RALT box), moves the AL #### box up above the altitude scale
float g_fHSDSymbolSize =
    0.05f; // Wombat778 11-13-03 Allows manual setting of the HSD Symbol size. Default is 0.05f
bool g_bAutoScaleFonts =
    true; // Wombat778 12-10-03 When set to true, cockpit fonts will be automatically increased one step at 1600.
int g_n6DOFTIR =
    0; // Cobra - 0 = TIR Yaw, Pitch and Roll  1 = TIR Yaw, Pitch, Roll, X, Y Z  2 = TIR Yaw, Pitch, Roll and FOV zoom
float g_fTIRMinimumFOV =
    5.0f; // Cobra - Sets the minimum allowed TIR FOV (forward) to 5 degrees
float g_fTIRMaximumFOV =
    100.0f; // Cobra - Sets the maximum allowed TIR FOV (back) to 100 degrees
float g_fMinimumFOV =
    5.0f; // Wombat778 1-15-04 Sets the minimum allowed FOV to 5 degrees
float g_fMaximumFOV =
    100.0f; // Wombat778 1-15-03 changed from 80.0 to 100.0 10-11-03 Sets the maximum allowed FOV to 80 degrees
float g_fDefaultFOV =
    65.0f; // Wombat778 10-31-03 Sets the default FOV to 60 degrees -- Cobra - Changed to 65 for 3D pit default
float g_fFOVIncrement =
    5.0f; // Wombat778 9-27-03 Sets FOV increment to 5 degrees
float g_fNarrowFOV =
    20.0f; // Wombat778 2-20-04 Sets the FOV of the "look closer" command
float g_fWideviewFOV =
    0.0f; // Wombat778 2-20-04 Sets the FOV of the wide view cockpit.  When 0, auto switching is disabled.
float g_fMeanTimeBetweenFailures =
    0.0f; // Wombat778 2-24-04 Sets the MTBF. If nonzero, this will override the setting in the aircraft dat file.
bool g_bEnableRandomFailures =
    false; // Wombat778 2-24-04 Enables random failures.  If set to 1, the MeanTimeBetweenFailures value in either the ac.dat or g_fMeanTimeBetweenFailures will be used
bool g_b2DPitWingFOVFix =
    true; // Wombat778 2-25-04 Makes the 3d wings/ordinance in the 2d pit exempt from FOV changes. This prevents the wings from becoming "disembodied" from the plane
float g_fJDAMLift =
    31.9f; // Wombat778 3-12-04 Sets the amount of "lift" that JSOW's have.  This will increase their range.
float g_fAIJSOWmaxRange = 40.0f; // Cobra - Sets the maximum JSOW range (NM).
bool g_bOldFontTexelFix =
    false; // Wombat778 4-01-04 Adds the old texel alignment font fix for cards that dont work with the proper method
int g_nShow2DPitErrors =
    0; // Wombat778 3-23-04 When false, all error message boxes about 2d pit errors will be supressed.  When 1, only critical issues will be shown. When 2, all errors will be shown. Errors only show in windowed mode.
bool g_bFilter2DPit =
    true; // Wombat778 3-30-04 Enable filtering in the 2D cockpit.  Improves smoothness
int g_nNewFPSCounter =
    1; // Wombat778 3-24-04 Use accurate FPS counter that counts number of frames per time unit. When 0, old FPS counter is used. Number is the number of updates per second. 1 is the most accurate
bool g_bCrackFix =
    false; // Wombat778 4-02-04 Reenable the "old" crack fix, as it may be useful for some people with older card at high aa and pit filtering
bool g_bResizeUsesResMgr =
    false; // Wombat778 4-14-04 Make the resizer ignore the resource manager (skip cpdata.zip) when looking for a pit to resize. This allows rescaling to 1024
bool g_bPadlockHudColor =
    true; // Wombat778 4-28-04 Enables the new padlock box color that Unz implemented
int g_nMiniDump =
    0; // Wombat778 5-01-04 When greater than -1, minidumps called "dumplog.dmp" will be created on a crash. The number denotes the type of dump that will be created. If < 0, no dump will be made.
bool g_bCheckFeatureIndex =
    false; // Wombat778 5-15-04 When enabled, there is a check to ensure that feature indexes in the PHD data are within range
bool g_bMachAsiDial =
    false; // Wombat778 7-09-04 When enabled, the MachASI callback is treated as a dial instead of a MachASI object
bool g_bNew2DTrackIR =
    true; // Wombat778 11-15-04 Enables the new 2D pit TrackIR code
bool g_bSync2D3DPit =
    false; // Wombat778 11-17-04 Causes the view to remain rougly the same when switching between 2d and 3d pits.  A prerequisite for the hybrid pit mode
float g_fHybridPitThreshold1 =
    10.0f; // Wombat778 11-18-04 Sets the number of degrees of movement required before a pit mode switch (in hybrid pit mode) from 2D->3D pit
float g_fHybridPitThreshold2 =
    2.5f; // Wombat778 11-18-04 Sets the number of degrees of movement required before a pit mode switch (in hybrid pit mode) from 3D->2D pit
int g_nHybridPitModeDelay =
    1000; // Wombat778 11-18-04 Sets the number of milliseconds of movement below the threshold before a switch from 3d to 2d pit (in hybrid pit mode)
float g_fEXPfactor = 0.5f; // 50% cursorspeed in EXP
float g_fDBS1factor = 0.75f; // 35% cursorspeed in DBS1
float g_fDBS2factor = 0.85f; // 20% cursorspeed in DBS2
float g_fePropFactor =
    40.0f; // Mnvers.cpp - to control restricted speed (curMaxStoreSpeed) for AI
float g_fSunPadlockTimeout =
    1.5f; // After how many seconds look on a padlocked object into the sun break lock
int g_nGroundAttackTime =
    6; // how many minutes after SetupAGMode the AI will continue to do a ground attack
int g_nSeadAttackTime =
    4; // how many minutes after SetupAGMode the AI will continue to do a Sead ground attack
int g_nStrikeAttackTime =
    6; // how many minutes after SetupAGMode the AI will continue to do a Strike ground attack
int g_nCASAttackTime =
    6; // how many minutes after SetupAGMode the AI will continue to do a CAS ground attack
int g_nAIshootLookShootTime =
    45; // Cobra - how many seconds between Wingman AG attack messages
bool g_bAGTargetWPFix =
    false; // stop skipping of target WP because of departure time for AGMissions if several conditions are met
bool g_bAlwaysAnisotropic =
    false; // if true, the "Anisotropic" button in gfx setup is always on (workaround for GF3)
float g_fTgtDZFactor =
    0.0F; // factor to reduce targetDZ when track has been lost - for fixing ballistic missiles
bool g_bNoAAAEventRecords =
    false; // don't record AAA shots at the player to event list
int g_nATCTaxiOrderFix =
    0; // 1 = fixes player (09:36 takeoff) behind AI planes (09:37 takeoff)
bool g_bEmergencyJettisonFix =
    true; // just check not to drop AA weapons and ECM for all
float g_fDBS1ScanRateFactor = 0.25f; //JAM 13Oct03
float g_fDBS2ScanRateFactor = 0.05f; //JAM 13Oct03
bool g_bACMIRecordMsgOff =
    true; // JPG 10 Jan 04 Turns off the "RECORDING: +++" stuff when ACMI is on
bool g_bF4CommsMTU = false; // Unz MTU switch activation
//extern "C" bool g_bF4CommsKillPL = false ; // Booster and Unz switch to Kill packet loss routine
/* Retro TrackIR stuff.. */
int g_nTrackIRSampleFreq =
    0x200; // Retro 02/10/03 - how fast a 2d screen can change using TIR
float g_fTIR2DPitchPercentage = 0.7f; // Retro 02/10/03
float g_fTIR2DYawPercentage = 0.7f; // Retro 02/10/03
/* ..ends */

/* Retro RadioSubTitle stuff */
int g_nNumberOfSubTitles =
    10; // Retro 20Dec2003 - max number of simultaneously drawn messages
int g_nSubTitleTTL =
    10000; // Retro 20Dec2003 - time a message will be displayed on the screen, in ms
char g_strRadioflightCol[0x40] = ""; // Retro 27Dec2003
char g_strRadiotoPackageCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioToFromPackageCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioTeamCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioProximityCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioWorldCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioTowerCol[0x40] = ""; // Retro 27Dec2003
char g_strRadioStandardCol[0x40] = ""; // Retro 27Dec2003
/* ..ends */

// Retro 25Dec2003 for the DisplacementCam
bool g_bEnableDisplacementCam = false;

// Retro 17Feb2004
int g_nSaturationSmall = 9500; // 5% axis saturation
int g_nSaturationMedium = 9000; // 10% axis saturation
int g_nSaturationLarge = 8500; // 15% axis saturation
int g_nDeadzoneSmall = 100; // 1% deadzone
int g_nDeadzoneMedium = 500; // 5% deadzone
int g_nDeadzoneLarge = 1000; // 10% deadzone
int g_nDeadzoneHuge = 2000; // 20% deadzone
// these values are the actual sensitivity * 1000 (slider needs ints, but the axisvals are in rads)
int g_nMouseLookSensMax = 1700;
int g_nMouseLookSensMin = 200;
// these values are "1:1" (no factor or such)
int g_nMouseWheelSensMax = 10;
int g_nMouseWheelSensMin = 1;
int g_nKeyPOVSensMax = 180; // 180 degrees per second
int g_nKeyPOVSensMin = 30; // 30 degrees per second
// Retro 17Feb2004 end

bool g_bUseNewSmoothing =
    false; // Retro 20Feb2004 - if enabled uses a new smoothing algorithm that however does not work
//  for bank/pitch/yaw/throttle(1+2) yet
bool g_bDisplayAxisValues =
    false; // Retro 25Feb2004 - shows the values of all analogue axis, for debugging purposes only

bool g_bPilotEntertainment = false; // Retro 3Jan2004 - enable winamp interface
int g_nWinAmpInitVolume =
    204; // Retro 3Jan2004 - inital playback volume (valid between 0 and 255)

int g_nBWMaxDeltaTime =
    1; // true = use maximum value restriction, false = set 0 and return
int g_nBWCheckDeltaTime = 5000; // maximum value of delta_time in capi.c
int g_nVUMaxDeltaTime = 5000; // maximum value of delta_time in vuevent.cpp
bool g_bCampSavedMenuHack = true;
#ifdef _DEBUG
bool g_bActivateDebugStuff = false;
#else
bool g_bActivateDebugStuff =
    false; // to activate .label and .fuel chat line switch
#endif
bool g_bActivateMissileDebug = false; // FRB
float g_fMoverVrValue =
    450.0f; // bogus Vr value in Radar.cpp - seems a bit too high - must test how change effects the AI
bool g_bEmptyFilenameFix = true; // fixes savings of "no name" files
float g_fRAPDistance =
    3.0F; // used in MissileEngage() function to decide at which distance we start to roll and pull
bool g_bLabelRadialFix = true; // Fix for label display at screen edges
bool g_bLabelShowDistance =
    false; // If wanted, also show the distance to the target
bool g_bCheckForMode =
    true; // saw lead at takeoff asking wingman to do bvrengagement
bool g_bRQDFix = true; // Fix RQD C/S readout in ICP CRUS page
int g_nSessionTimeout =
    30; // 30 seconds to timeout a disconnected session (might be a bit too high...)
int g_nSessionUpdateRate = 15; // 15 seconds session update
int g_nMaxInterceptDistance =
    60; // only divert flights within 60 nm distance to the target
bool g_bNewSensorPrecision = true;
bool g_bSAM2D3DHandover =
    false; // 2D-3D target handover to SAMs doesn't really work this way - turn off
int g_nChooseBullseyeFix = 0; // theater fix for finding best bullseye position
/* 0x01 = use bullseye central position from campaign trigger files
   0x02 = change bullseye at each new day (should be tested before activated - what happens in flight, Multiplayer ?)
*/
int g_nSoundSwitchFix = 0x03;
/* 0x01 = activate "DoSoundSetup" in TheaterDef.cpp
   0x02 = add a fix in VM::ResetVoices - I think that garbage in this variable after sound switching
          can cause chatter messages not to be processed in PlayRadioMessage...*/

int g_nDFRegenerateFix = 0x03; // fix for DF regenerations
/* 0x01 = Fix in RegenerateMessage.cpp
 0x02 = Fix in CampUpd\Dogfight.cpp (not sure if this is really needed - but we let it in */
bool g_bAllowOverload =
    true; // Allow takeoff even when overloaded - the player may decide...
bool g_bACPlayerCTDFix =
    true; // When a player CTD's, put aircraft back to host's AI control
bool g_bSetWaypointNumFix =
    false; // Older fix from S.G. in Navfcc.cpp - must still be tested as AI uses this function, too
float g_fLethalRadiusModifier = 1.5f; // used in 0x20 condition
int g_nMissileFix = 0x7f; // several missile fixes:
/*

 0x01 "Bomb missile" flag support -> do a ground/feature impact missile end instead
     of lethalradius detonation
 0x02 also check if range*range > lethalRadiusSqrd at "closestApprch" flag
 0x04 Use ArmingDelay MissileEndMessage instead of MinTime if warhead is
 not armed (fixes missiles being able to apply proximity damage while
 warhead is unarmed)
 0x08 Do Proximity damage to the missile's target if we didn't hit it directly
     (for example if missile lost seeker track and hits the dirt)
 0x10 Don't do the change to "NotDone" in Missmain.cpp when we have "closestApprch" flag already set
         hope this finally fixes floating missiles on the ground...
 0x20 bring missile to an end if missile sensor lost lock on target and we are outside 2 times
 of lethalrange to last known position
 0x40 Change targetDZ when target lost by g_fTgtDZFactor
 0x80 Use correct missile/bomb drop sound (+ flag 0x01)
 0x100   Fix for JDAM - have always cloud LOS if weapon flag 0x400 is set
*/

bool g_bDarkHudFix =
    true; // fix for the host player getting a dark HUD in TAKEOFF/TAXI mode

float g_fBombMissileAltitude =
    13000.0f; // altitude at which "bomb-like" missiles are being released
int g_nFogRenderState =
    0x01; // 0x01 turn on the D3D call m_pD3DD->SetRenderState in context.cpp
// 0x02 turns on StateStack::SetFog call to context->SetState
// which seems, according to comment, to be only some test code...
bool g_bTankerFMFix = true; // fix for tankers simple af flightmodel
//M.N.
bool g_bAppendToBriefingFile = false;
int g_nPrintToFile = 0x00; // MNLOOK set to 00 for release
/*  0x00 = print out
 0x01 = only print to file
    0x02 = print out and to file*/

int g_nGfxFix = 0x00; // turn all fixes off by default


/*
 0x01 activates 2D clipping fix
 0x02 activates ScatterPlot clipping fix
 0x04 activates 3D OTWSky clipping fix (sun, moon)
 0x08 does new clip code only for 2D drawables (removed, causes AG radar not to work anymore)
 */
bool g_bExitCampSelectFix = true;
bool g_bAGNoBVRWVR = false; // stops AG missions from doing any BVR/WVR checks
// Refuel debugging:
unsigned long gFuelState =
    0; // to set SimDriver.GetPlayerEntity()'s fuel by ".fuel" chat command

// DEBUG LABELING:

int g_nShowDebugLabels = 0; // give each label type a bit
int g_nMaxDebugLabel =
    0x40000000; // 2002-04-01 MODIFIED BY S.G. Bumped up to highest without being negative

/*
 DEBUG LABELS:

 0x01 Aircraft current mode
 0x02 Missile mode (boost, sustaion, terminal) speed and altitude, Active state
 0x04 SAM radar modes
 0x08 BVR modes
 0x10 WVR modes
 0x20 Energy state modes
 0x40 add current radar mode (RWS, TWS, STT) to 0x08 and 0x10
 0x80 Aircraft Pstick, Rstick, Throttle, Pedal
 0x100 Reset all aircraft labels
 0x200 Radar Digi Emitting/Not Emitting
 0x400 SAM sensor track
 0x800 Refueling: Tanker speed/altitude, refueling aircraft speed, tankerdistance, fuel level
 0x1000 Aircraft Identified/NotIdentified
 0x2000 Fuel level of aircraft
 0x4000 IL78 totalrange value - for fixing IL78Factor in aircraft data files
 0x8000 add flight model (SIMPLE/COMPLEX) to labels 0x01, 0x08, 0x10, 0x20, 0x80
 0x10000 Mnvers.cpp - debugging of afterburner stuff
 0x20000 Refuel.cpp - Relative position to boom
 0x40000 Actions.cpp - show label if aborting in AirbaseCheck
 0x80000 landme.cpp - current taxi point and type
 0x100000 Show aircrafts speed, heading, altitude
 0x200000 Show trackpoint location of aircraft (trackX/trackY/trackZ)
 0x400000 Show player's wing current maneuver (wingactions.cpp)
 0x800000 Show aircrafts "self" pointer address
 0x1000000 Free to use
 0x2000000 Free to use
 0x4000000 Free to use
 0x8000000 Free to use
 0x10000000 Free to use
 0x20000000 Free to use
    0x40000000 Max debug (Resets all aircraft labels)
*/

// a.s. begin
bool g_bEnableMfdColors = true; // enables transparent and colored Mfds
float g_fMfdTransparency =
    50; // set transparence of Mfds as a percentage value, e.g. 100 means no transparency (255), 80 means 20% transparency
float g_fMfdRed =
    0; // set brightness of red as a percentage value for Mfds, e.g. 100 means brightness of 255
float g_fMfdGreen =
    30; // set brightness of green as a percentage value for Mfds, e.g. 100 means brightness of 255
float g_fMfdBlue =
    0; // set brightness of blue as a percentage value for Mfds, e.g. 100 means brightness of 255
bool g_bEnableMfdSize = true; // enables resizing of Mfds
float g_fMfd_p_Size =
    90; // set size of Mfds as a percentage value of normal size (154)
// a.s. end
bool g_bMavFixes = true; // a.s. New code for slewing MAVs.
bool g_bMavFix2 =
    false; // MN When designating inside the 40 nm distance in BORE, and slewing outside, the HUD designation box got stuck
bool g_bLgbFixes = true; // a.s. New code for slewing LGBs.
bool g_brebuildbobbleFix = true;
bool g_bMPFix = true;
bool g_bMPFix2 = true;
bool g_bMPFix3 = true;
bool g_bMPFix4 = true;
int g_nMPPowerXmitThreshold =
    1; // MLR 3/22/2004 - This is the threshold for sending the RPM value to other players, lower values are more fluid, but eat more bandwidth


float MinBwForOtherData = 1000.0f;
float g_fclientbwforupdatesmodifyerMAX = 0.8f;
float g_fclientbwforupdatesmodifyerMIN = 0.7f;
float g_fReliablemsgwaitMAX = 60000;

bool g_bDisableMissleEngGlow =
    true; // MLR 2003-10-11 disable craptastic engine glow.
bool g_bSMSPylonLoadingFix =
    false; // MLR 2003-10-16 enable the code that load 2 slot pylons CORRECTLY.
// disabled by default because it breaks existing models that work around the problem.
bool g_bWeaponStepToGun =
    false; // MLR 3/13/2004 - allow the gun to be removed from the normal weapon step
bool g_bEnableDopplerSound = false; // MLR 2003-10-17
float g_fSoundDopplerFactor = 1.0; // MLR 2003-10-17
float g_fSoundRolloffFactor = 1.0; // MLR affects how sounds are attenuated.
//float g_fSoundDopplerBlend   = 30.0;  // MLR it's really dependent on framerate methinks // MLR 12/3/2003 - Obsolete
bool g_bSoundDistanceEffect =
    false; // MLR simulate the effect of distance on some sounds.
int g_nSoundUpdateMS =
    50; // MLR how many milliseconds must elapse before the sound code updates.
bool g_bNewEngineSounds = false; // MLR new style engine sounds
bool g_bSoundHearVMSExternal =
    true; // MLR enable/disable VMS sounds when in the external view.
// bool g_bSoundDynamicAllocate = false;  // MLR 2003-11-30 enable allocating sound buffers on the fly  // MLR 12/3/2003 - Not implemented yet

float g_fACMIAnimRecordTimer =
    .1f; // MLR 3/2/2004 - seconds between recording a/c animation data

bool g_bHUDFix =
    true; //Smeghead 14-Oct-2003: HUD_Fixes.pdf changes on/off switch.


// TJL 10/24/03
bool g_bLargeStrike =
    false; // TJL 10/24/03 Allows for campaign to generate > 4 ship strike packages
bool g_bTakeoffSound =
    false; // TJL 10/26/03 Allows for removal of annoying takeoff.wav
bool g_bTurb = true; //TJL 03/14/04 Turbulence Code

// MLR 2/4/2004 - these are the defaults for when the ac.dat file does not contain the data
float g_fA2GJDAMAlt = 20000.0f; //TJL 10/27/03 Sets AI JDAM attack altitude
float g_fA2GJSOWAlt = 25000.0f; //TJL 10/27/03 Sets AI JSOW attack altitude
float g_fA2GHarmAlt =
    20000.0f; //TJL 10/27/03 Sets AI HARM attack altitude (all set to SP3 defaults)
float g_fA2GAGMAlt = 4000.0f; //TJL 10/27/03 Sets AI AGM attack altitude
float g_fA2GGBUAlt = 13000.0f; //TJL 10/27/03 Sets AI GBU attack altitude
float g_fA2GDumbHDAlt = 250.0f; //TJL 10/27/03 Sets AI Durandal attack altitude
float g_fA2GClusterAlt =
    5000.0f; //TJL 10/27/03 Sets AI Cluster Bomb attack altitude
float g_fA2GDumbLDAlt = 25000.0f; //TJL 10/27/03 Sets AI Generic attack altitude
float g_fA2GGenericBombAlt =
    15000.0f; //TJL 10/27/03 Sets AI Generic Bomb attack altitude
float g_fA2GGunRocketAlt =
    1000.0f; //TJL 10/27/03 Sets AI Gun and Rocket altitude
float g_fA2GCameraAlt = 7000.0f; //TJL 10/27/03 Sets AI BDA/Recon altitude

bool g_bScramble = true; // TJL 11/02/03 Enable Scramble missions
bool g_bhudAOA = true; // TJL 11/09/03 Enable HUD AOA indicator
bool g_bnoRadStutter =
    true; //TJL 11/25/03 Stops airplane 0.5 second stutter when in AG mode.
bool g_bRollInertia = true; //TJL 01/06/04 Do Roll Inertia code

bool g_bLensFlare = true; // THW 2003-11-10 Disable Lens Flare
bool g_bDisableHighFartiles =
    true; //THW 2003-11-14 Never let the fartiles kick in at high altitudes (default: 1)
float g_fTexDetailFactor =
    2.0f; //THW 2003-11-14 Use Higher-Res textures at higher altitudes (BMS default: 2 / Original MPS: 1)
bool g_bBriefHTML = true; // THW 2003-12-07 Generate Briefing using HTML tags
//int g_nSeason = 0; //THW 2004-01-02 Select Season (0=Summer/default, 1= Autumn, 2=Winter)

// MD -- 20031221 - knob elevation control independent of mode and always followed for RWS/SAM and no-target TWS
bool g_bAntElevKnobFix = true;
// MD -- 20040209: enforce analog idle/cutoff value; affects startup and shutdown ops to be more
// like the real jet for players that have actual throttles with an idle/cutoff gate
bool g_bUseAnalogIdleCutoff = false;
// MD -- 20040209: a pad value to make sure joystick jitter/repeatability problems don't shutoff your engine by accident
int g_nIdleCutoffPad = 500;
// MD -- 20040613: enable per weapon pickle hold to release timers
bool g_bWeaponPickleDelays = true;
// MD -- 20040727: enable HSD to always draw steerpoint course line regardless of NAV mode/submode
bool g_bHsdStptFix = true;

bool g_bUnlimitedAmmo = false; //Cobra name says it all ;)
bool g_bUseNew3dpit =
    false; //ATARIBABY Use new 3dpit code - needs new 3d pit model
bool g_bStartIn3Dpit =
    true; // Cobra - start in 3D cockpit. PHASE 5/VR: default TRUE -- the 2D cockpit is being removed, virtual 3D cockpit by default
//bool g_bUse6DOFTir = false; // Retro 24Dez2004
float g_f3DHeadTilt = 15.0f; //Cobra - Head tilt when entering the 3D cockpit
float g_f3DPitFOV = 60.0f; //Cobra - FOV when entering the 3D cockpit

float g_fButtonScaler = 56.9f;
float g_fButtonZScaler = 56.9f;

//ATARIBABY Externalised parameters and multipliers for 3D pit dynamic head movement
float g_fDyn_Head_TiltMul =
    1.0f; //Controls how much pitch change influence head tilt
float g_fDyn_Head_TiltRndGMul =
    1.0f; //Controls random addition to tilt under G's
float g_fDyn_Head_RollMul =
    1.0f; //Controls how much roll change influence head roll
float g_fDyn_Head_PanMul =
    1.0f; //Controls how much yaw change influence head pan
float g_fDyn_Head_TiltRateMul =
    1.0f; //Controls speed of head tilt change to new pos
float g_fDyn_Head_TiltGRateMul =
    0.5; //Controls influence of Gs on speed of head tilt change to new pos
float g_fDyn_Head_RollRate =
    2.0f; //Controls speed of head roll change to new pos
float g_fDyn_Head_PanRate = 1.0f; //Controls speed of head pan change to new pos

float g_fdpitStart = 0600; //Cobra TJL 11/08/04
float g_fdpitStop = 1800; //Cobra TJL 11/08/04
float g_fTaxiEarly =
    75.0f; // RAS - Early taxi time in seconds  - Cobra - changed from 100 to 75


// COBRA - Red - NEW DX ENGINE
bool g_bUse_DX_Engine = true;

static ConfigOption<bool> BoolOpts[] = {
    {"HmcsSlaveSeeker", &g_bHmcsSlaveSeeker}, // Artscout - 2026: JHMCS slaves the AIM-9 seeker to the helmet
    {"HmcsSlaveRadar", &g_bHmcsSlaveRadar},   // Artscout - 2026: JHMCS points ACM BORE down the helmet LOS
    {"HmcsHudBlank", &g_bHmcsHudBlank},       // Artscout - 2026: JHMCS blanks inside the HUD box
    {"HmcsLog", &g_bHmcsLog},                 // Artscout - 2026: JHMCS state line in FFDebug.log, 1/s
    {"EnableBindless", &g_bEnableBindless}, // textures by index from one resident heap (both backends)
    {"SensorSceneVulkan", &g_bSensorSceneVulkan}, // TGP/MAV/FLIR video in the MFD under Vulkan
    {"VsyncVrMirror",
     &g_bVsyncVrMirror}, // Artscout - 2026: vsync the desktop mirror in VR (off = headset paces the loop)
    {"AutoBuildVoiceBank",
     &g_bAutoBuildVoiceBank}, // Artscout - 2026: generate sounds/falcon_pcm.tlk on first run (radio chatter on x64)
    {"ObjZBiasEnable",
     &g_bObjZBiasEnable}, // Artscout - 2026: honour per-surface dwzBias in the object pass
    {"ObjLightMasks",
     &g_bObjLightMasks}, // Artscout - 2026: honour OwnLight/NotSelfLight in the object light set (strobe must not light its own jet)
    {"ObjSpotCones",
     &g_bObjSpotCones}, // Artscout - 2026: apply spot-light cones (F-16 beacon is a spot, not a 1500 ft omni lamp)
    {"ObjCullPit",
     &g_bObjCullPit}, // Artscout - 2026: cull pit-list draws too (wing stores ride the pit path -- fins!)
    {"ObjFog",
     &g_bObjFog}, // Artscout - 2026: fog lit world objects like the terrain (D3D12)
    {"ObjPixelLight",
     &g_bObjPixelLight}, // Artscout - 2026: per-pixel object lighting (small lamps stop washing whole panels)
    {"AlphaToCoverage",
     &g_bAlphaToCoverage}, // Artscout - 2026: alpha-tested object textures (windows, fences, lattices) are cut with alpha-to-coverage instead of a hard discard WHEN the target is multisampled (flat MSAA, or VrMsaaSamples). On by default; 0 = the old hard edge. Restart to apply.
    {"VrHmcsQuad",
     &g_bVrHmcsQuad}, // Artscout - 2026: draw the JHMCS symbology as a head-locked quad layer (the runtime keeps it glued to the head in hard turns) instead of into each eye image. D3D12 VR only. 0 = in-eye (the old way). Restart to apply.
    {"WorldShadow",
     &g_bWorldShadow}, // Artscout - 2026: WORLD sun shadows. The frame's object draw lists are replayed depth-only into a camera-centred sun-space map (D3D12 only); buildings, vehicles and aircraft then darken the sun term on the ground and on each other. Written, not yet flown: default OFF. Restart to apply.
    {"CpuTerrainXform",
     &g_bCpuTerrainXform}, // Artscout - 2026: debug: 1 = run the legacy CPU terrain vertex transform + lighting even when GPU terrain draws (it is skipped by default: nothing reads it). Live.
    {"TerrainNoCull",
     &g_bTerrainNoCull}, // Artscout - 2026: debug: never frustum-cull terrain chunks (zero planes). Costs GPU time; tells whether the chunk cull causes a terrain dropout. Live.
    {"TerrainCrackDebug",
     &g_bTerrainCrackDebug}, // Artscout - 2026: debug: no sky dome / horizon filler, magenta eye clear -> any hole through the terrain shows magenta (VR eye path). Restart to apply.
    {"GpuProf",
     &g_bGpuProf}, // Artscout - 2026: D3D12 per-pass GPU timing -> "[GPUPROF]" lines in FFDebug.log every 5 s (default on)
    {"CampMapShipWrecks",
     &g_bCampMapShipWrecks}, // Artscout - 2026: destroyed ships stay as dark wreck markers
    {"NavalMoveFix", &g_bNavalMoveFix}, // 1 = ships follow their route cell by cell
    {"NavalSeaMask", &g_bNavalSeaMask}, // 1 = ships keep off 3D land the 1 km grid calls water
    {"CampMapNeutralShips", &g_bCampMapNeutralShips}, // 1 = neutral ships are drawn without being spotted
    {"CampMapShipGhosts",
     &g_bCampMapShipGhosts}, // Artscout - 2026: lost enemy ships stay as dim last-known icons
    {"CampMapIconHealth",
     &g_bCampMapIconHealth}, // Artscout - 2026: darken objective icons by damage
    {"RailTrains", &g_bRailTrains}, // Artscout - 2026: trains on the rail routes (railnet.cpp)
    {"RailTroops", &g_bRailTroops}, // Artscout - 2026: battalions may ride the railway
    {"AlliedCapture", &g_bAlliedCapture}, // allied armies at the front get capture orders of their own
    {"AlliedCounterattack", &g_bAlliedCounterattack}, // allied armies at the front trigger a counteroffensive
    {"RailHomeOnly", &g_bRailHomeOnly}, // Artscout - 2026: troop trains only on track of friendly origin
    {"RailWave", &g_bRailWave}, // Artscout - 2026: rail mobilisation (China wave)
    {"CampRailLines", &g_bCampRailLines}, // Artscout - 2026: campaign map draws the rail routes
    {"RailMapAllTrains", &g_bRailMapAllTrains}, // Artscout - 2026: mark enemy trains too (test aid)
    {"RailBridgeCuts", &g_bRailBridgeCuts}, // Artscout - 2026: a dropped bridge cuts the railway
    {"RailBridgeObjs", &g_bRailBridgeObjs}, // Artscout - 2026: rail bridges with no bridge objective get one
    {"RailTrack", &g_bRailTrack}, // Artscout - 2026: draw the track strip in 3D (pilot)
    {"ParticlesLast", &g_bParticlesLast}, // Artscout - 2026: GPU particles after the DX2D quads (clouds over dust)
    {"RailTrackLog", &g_bRailTrackLog}, // Artscout - 2026: log track pieces and ground mismatch
    {"PitShadow",
     &g_bPitShadow}, // Artscout - 2026: cockpit sun shadows (depth-only pit replay + PS lookup)
    {"CloudShadow",
     &g_bCloudShadow}, // Artscout - 2026: cumulus shadows on ground, objects and pit
    {"CloudShadowLog",
     &g_bCloudShadowLog}, // Artscout - 2026: log cloud shadow mask rebuilds
    {"ToneMapGT7",
     &g_bToneMapGT7}, // Artscout - 2026: FP16 HDR scene + GT7 tone mapping (D3D12)
    {"LightFalloffD3D7",
     &g_bLightFalloffD3D7}, // Artscout - 2026: authored D3D7 light attenuation, not the linear ramp
    {"LightSprites",
     &g_bLightSprites}, // Artscout - 2026: synthetic glow at each dynamic light (for lamps with no lens geometry)
    {"ObjEmissiveAll",
     &g_bObjEmissiveAll}, // Artscout - 2026: D3D7 emissive-from-COLOR2 on every surface (lamp lenses, AB plume)
    {"PitEmissive",
     &g_bPitEmissive}, // Artscout - 2026: extend that blanket emissive to the 3D cockpit too (off: the pit's COLOR2 is baked shading)
    {"VrHandTracking", &g_bVrHandTracking}, // skeletal gloves from XR hand tracking (fallback: controller morph)
    {"VrSkinSwapHands", &g_bVrSkinSwapHands}, // swap which mesh each tracked hand wears
    {"VrHandDump", &g_bVrHandDump}, // dump raw XR joint geometry (diag: inferred clench vs skinning bug)
    // { "EnableCATIIIExtension", &g_bEnableCATIIIExtension }, MI
    {"UseDxEngine", &g_bUse_DX_Engine},
    {"ForceDXMultiThreadedCoopLevel", &g_bForceDXMultiThreadedCoopLevel},
    {"EnableABRelocation", &g_bEnableABRelocation},
    {"EnableWeatherExtensions", &g_bEnableWeatherExtensions},
    {"EnableWindsAloft", &g_bEnableWindsAloft},
    {"EnableNonPersistentTextures", &g_bEnableNonPersistentTextures},
    {"EnableStaticTerrainTextures", &g_bEnableStaticTerrainTextures},
    // { "EnableAircraftLimits", &g_bEnableAircraftLimits }, MI
    // { "EnableArmingDelay", &g_bArmingDelay }, MI
    // { "EnableHardCoreReal", &g_bHardCoreReal }, MI
    {"CheckBltStatusBeforeFlip", &g_bCheckBltStatusBeforeFlip},
    {"EnableUplink", &g_bEnableUplink},
    {"EnableColorMfd", &g_bEnableColorMfd},
    {"NewDamageEffects", &g_bNewDamageEffects},
    {"DisableFunkyChicken", &g_bDisableFunkyChicken},
    //JAM 01Dec03 { "ForceSoftwareGUI", &g_bForceSoftwareGUI },
    {"SmartScaling", &g_bSmartScaling},
    {"FloatingBullseye", &g_bFloatingBullseye},
    {"DisableCrashEjectCourtMartials", &g_bDisableCrashEjectCourtMartials},
    //JAM 20Sep03  { "UseMipMaps", &g_bUseMipMaps },
    {"ShowMipUsage", &g_bShowMipUsage},
    {"SmartCombatAP", &g_bSmartCombatAP},
    {"NoRPMOnHUD", &g_bNoRPMOnHud},
    {"CATIIIDefault", &g_bCATIIIDefault},
    // { "RealisticAvionics", &g_bRealisticAvionics },
    {"EPAFRadarCues", &g_bEPAFRadarCues},
    {"RadarJamChevrons", &g_bRadarJamChevrons},
    {"AWACSSupport", &g_bAWACSSupport},
    // { "Voodoo12Compatible", &g_bVoodoo12Compatible},
    {"AWACSRequired", &g_bAWACSRequired},
    {"Use3dSound",
     &g_bUse3dSound}, // MLR 2003-11-17 Going to hardcode this on // MLR 12/7/2003 - renabled
    {"OldSoundAlg",
     &g_bOldSoundAlg}, // MLR 2003-11-17 Going to hardcode this on // MLR 12/7/2003 - renabled
    {"MultiEngineSound", &g_bMultiEngineSound}, // MLR 5/18/2004 -
    {"MFDHighContrast", &g_bMFDHighContrast},
    {"IFlyMirage", &g_bIFlyMirage},
    {"PowerGrid", &g_bPowerGrid},
    {"LogCampProducers",
     &g_bLogCampProducers}, // Artscout - 2026: census the campaign's supply producers
    {"LogCampMenu",
     &g_bLogCampMenu}, // Artscout - 2026: trace the "Build package" submenu rebuild
    {"CampFlotLine",
     &g_bCampFlotLine}, // Artscout - 2026: draw the forward line of own troops
    {"CampaignPackageTakeoffLock",
     &g_bCampaignPackageTakeoffLock}, // Artscout - 2026: pin new campaign packages to takeoff, not TOT
    {"CampaignPackageWindow",
     &g_bCampaignPackageWindow}, // Artscout - 2026: load the never-wired Add Package window
    {"ReconRtt", &g_bReconRtt}, // Artscout - 2026: recon terrain via off-screen RTT
    {"LogMenuTextures",
     &g_bLogMenuTextures}, // Artscout - 2026: diagnose untextured menu 3D models
    {"LogMenuViewer",
     &g_bLogMenuViewer}, // Artscout - 2026: diagnose menu 3D viewer camera framing
    {"CampMapFromTerrain",
     &g_bCampMapFromTerrain}, // Artscout - 2026: build the campaign map from terrain posts
    {"CampMapFlipNS", &g_bCampMapFlipNS}, // Artscout - 2026: mirror it north-south
    {"CampMapFlipEW", &g_bCampMapFlipEW}, // Artscout - 2026: mirror it east-west
    {"CampMapDetail",
     &g_bCampMapDetail}, // Artscout - 2026: zoomed-in map drawn from the ground tiles, not magnified posts
    {"CampMapTileColors",
     &g_bCampMapTileColors}, // Artscout - 2026: base map coloured from the tiles, not the post colour byte
    {"LogCampMapDetail",
     &g_bLogCampMapDetail}, // Artscout - 2026: trace each detail rebuild to FFDebug.log
    {"LogJfs",
     &g_bLogJfs}, // Artscout - 2026: why a JFS switch press did or did not start the JFS
    {"LogAssign",
     &g_bLogAssign}, // Artscout - 2026: trace the controller button-assignment dialog
    {"HudCanopyOcclude",
     &g_bHudCanopyOcclude}, // Artscout - 2026: cockpit structure occludes the collimated HUD
    {"CampaignAddMission",
     &g_bCampaignAddMission}, // Artscout - 2026: right-click a target in campaign to build a flight/package
    {"ShowFpsOnStart",
     &g_bShowFpsOnStart}, // Artscout - 2026: frame-rate counter on from mission start
    {"UseMappedFiles", &g_bUseMappedFiles},
    // { "UserRadioVoice", &g_bUserRadioVoice },
    {"NewFm", &g_bNewFm},
    {"RealisticAttrition", &g_bRealisticAttrition},
    {"PlayerGroundHold", &g_bPlayerGroundHold}, // 1 = the AI leaves a battalion you moved alone until it arrives
    {"GtmReserveFarthest", &g_bGtmReserveFarthest}, // 1 = rear reserves are moved forward first
    {"WaterObjectiveFix", &g_bWaterObjectiveFix}, // 1 = ports and coastal objectives can be reached and captured
    {"GtmReserveFix", &g_bGtmReserveFix}, // 1 = reserves move up while the side is on the offensive
    {"GtmCaptureFront", &g_bGtmCaptureFront}, // 1 = capture orders also go to front-line bridges, junctions and other non-secondary objectives
    {"SupplyNeedFix", &g_bSupplyNeedFix}, // 1 = a unit's surplus can no longer zero everyone's resupply
    {"GridPathPartial", &g_bGridPathPartial}, // 1 = units heading for a far waypoint move on along the partial route
    {"ReserveHold", &g_bReserveHold}, // 1 = reserves stop shuttling back and forth
    {"SupplyStocks", &g_bSupplyStocks}, // 1 = regional stocks in depots and army bases (experiment)
    {"StoresProduce", &g_bStoresProduce}, // 1 = ... and they still produce
    {"StoresNoProd", &g_bStoresNoProd}, // campaign: depots and army bases do not produce supply (factories and ports do)
    {"AirReinforcementFix", &g_bAirReinforcementFix}, // campaign: air reinforcements get tasked
    {"ChinaOwnTeam", &g_bChinaOwn}, // campaign: China stays a team of its own when it joins (not folded into DPRK)
    {"NeutralNoUse", &g_bNeutralNoUse}, // campaign: a team at war with nobody uses no battalion supply
    {"NeutralHold", &g_bNeutralHold}, // campaign: battalions of a team at war with nobody hold where they are
    {"InitIndependent", &g_bInitIndependent}, // campaign: each team gets its own initiative against the coalition at war with it
    {"AirliftRunway", &g_bAirliftRunway}, // 1 = no airlift credit for a landing at an airbase with no working runway
    {"AirliftNeed", &g_bAirliftNeed}, // 1 = airlift credit is capped by the need around the destination
    {"AirFuelAware", &g_bAirFuelAware}, // 1 = air tasking skips squadrons the air fuel model would refuse
    {"ProdCutGndFuel", &g_bProdCutGndFuel}, // campaign experiment: see ProdCutTeam
    {"SupportNoCapture", &g_bSupportNoCapture}, // campaign: artillery and air-defence battalions do not capture objectives
    {"UnitLogicFixes", &g_bUnitLogicFixes}, // campaign: dead slots don't fire, reset Battalion ChooseTactic globals, DetectVs IsUnit guard, engineer bridge GetType, ship/flight waypoint arrival
    {"AirDetectFixes", &g_bAirDetectFixes}, // campaign: CanDetect !IsEmitting returns 0, SamMapData alliance check, RequestIntercept arg order, CollectWeapons max_salvos loop fix
    {"SupplyLogicFixes", &g_bSupplyLogicFixes}, // campaign: fix replacement-pool deletion bug, FindNearestSupplySource team check, ground no-fuel top-up
    {"RailFixes", &g_bRailFixes}, // campaign: rail supply trains don't drain aircraft FuelAvail, supply allies, fix s==1 truncation
    {"SeparatedEconomy", &g_bSeparatedEconomy}, // campaign: Factories/Ports produce only; Depots gate ground supply; Army Bases gate ground replacements
    {"GroundCombatVfx", &g_bGroundCombatVfx}, // 3D VFX: staggered distant artillery/armor barrages, tank muzzle flashes, burning wrecks, and night terrain battle lights
    {"WeatherSmoothFix", &g_bWeatherSmoothFix}, // Weather/Cloud fixes: no cloud-shadow flicker, smooth front transitions, overcast visible from below, thick volumetric fog transition
    {"NavalFixes", &g_bNavalFixes}, // campaign: allied port use, NORD_STATION dock/resupply, ChooseTarget SetCombat fix, carrier XY sync & hull-kill enforcement, Aegis GCI, port damage & naval blockade on sea supply
    {"NavalConvoys", &g_bNavalConvoys}, // campaign: rear-to-front coastal fuel/supply convoy shipping lanes with real airbase fuel & frontline battalion supply delivery
    {"CampaignUiFixes", &g_bCampaignUiFixes}, // campaign UI: popup coord fix, enemy-only threat rings + overlay preserve, rich ATO target/TOT/preview/join, clickable news, hotkeys, battle/push overlay
    {"AttackersAttack", &g_bAttackersAttack}, // campaign: on the offensive, armour/mech battalions are not kept on secure/defend
    {"GarrisonBlocks", &g_bGarrisonBlocks}, // campaign: 1 = an objective cannot change owner while a battalion of its owner stands on it
    {"AmmoPools", &g_bAmmoPools}, // campaign: 1 = missiles and heavy shells come from per-battalion pools refilled by supply
    {"ReplSplitFix", &g_bReplSplitFix}, // 1 = ground units always keep a share of the replacement pool
    {"SupplySplitShares", &g_bSupplySplitShares}, // 1 = ground and air get separate shares of the supply pool
    {"AlertScramble", &g_bAlertScramble}, // 1 = alert flights scramble against intercepts
    {"InitTrueLosses", &g_bInitTrueLosses}, // 1 = initiative counts real losses
    {"GtmCaptureBestScore", &g_bGtmCaptureBestScore}, // far capture orders re-pointed at the best-scoring target in reach
    {"GtmCaptureNearest", &g_bGtmCaptureNearest}, // far capture orders re-pointed at the nearest valid target
    {"ArtFollowFront", &g_bArtFollowFront}, // 1 = artillery without a brigade moves into range of the nearest friendly battalion in the fight
    {"SupplyChargeFix", &g_bSupplyChargeFix}, // 1 = refused move steps cost no supply; firing pays its fractional supply cost
    {"ReserveNoPullback", &g_bReserveNoPullback}, // 1 = idle front-line battalions are not pulled back as reserves
    {"GtmKeepCapture", &g_bGtmKeepCapture}, // 1 = attacking battalions keep their target while it stays valid
    {"SupplyExactLoss", &g_bSupplyExactLoss}, // 1 = small supply shipments are not rounded away on long roads
    {"SupplyNews", &g_bSupplyNews}, // 1 = news line when war industry, fuel output or front-line supply changes tier
    {"GreyScaleMFD", &g_bGreyScaleMFD},
    {"IFFRWR", &g_bIFFRWR},
    {"3dCockpit", &g_b3dCockpit},
    {"RWR", &g_bRWR},
    {"BrightHUD", &g_bBrightHUD},

#if 0 // JPO
    { "3dHUD", &g_b3dHUD },
    { "3dRWR", &g_b3dRWR },
    { "3dICP", &g_b3dICP },
    { "3dDials", &g_b3dDials },
#endif
    {"3dMFDLeft", &g_b3dMFDLeft},
    {"3dMFDRight", &g_b3dMFDRight},
    {"3dDynamicPilotHead", &g_b3dDynamicPilotHead},
    {"SimpleFMUpdates", &g_bSimpleFMUpdates},
    {"NoMFDsIn1View", &g_bNoMFDsIn1View},
    {"Server", &g_bServer},
    {"ServerHostAll", &g_bServerHostAll},
    {"LogEvents", &g_bLogEvents},
    {"VoiceCom", &g_bVoiceCom},
    //#if 0
    {"woeir", &g_bwoeir},
    {"MLU", &g_bMLU},
    {"IFF", &g_bIFF}, //MI disabled until further notice
    //#endif
    {"INS", &g_bINS},
    {"RP5DataCompatiblity", &g_bRP5Comp},
    {"ModuleList", &g_bModuleList},
    {"HiResUI", &g_bHiResUI},
    {"UiAdapt", &g_bUiAdapt}, // Artscout - 2026: fit the stock layout to UiWidth/UiHeight
    {"SimFitWindow", &g_bSimFitWindow}, // Artscout - 2026: flat-screen sim at the window/monitor size
    {"VrUiCylinder", &g_bVrUiCylinder}, // Artscout - 2026: curved VR menu panel, 0 = flat quad
    {"AWACSFuel", &g_bAWACSFuel},
    // { "ShowManeuverLabels", &g_bShowManeuverLabels},
    {"FullScreenNVG", &g_bFullScreenNVG},
    {"LogUiErrors", &g_bLogUiErrors},
    {"LoadoutSquadStoreResupply", &g_bLoadoutSquadStoreResupply},
    {"DisplayTrees", &g_bDisplayTrees},
    {"RequestHelp", &g_bRequestHelp},
    {"LightsKC135", &g_bLightsKC135},
    {"AddACSizeVisual", &g_bAddACSizeVisual},
    // { "ShowFuelLabel", &g_bShowFuelLabel},
    {"NewRackData", &g_bNewRackData},
    {"BMSRackData", &g_bBMSRackData},
    {"HelosReloc", &g_bHelosReloc},
    {"ShowFlaps", &g_bShowFlaps},
    {"SlowButSafe", &g_bSlowButSafe},
    {"NewPadlock", &g_bNewPadlock},
    {"NoPadlockBoxes", &g_bNoPadlockBoxes},
    {"PitchLimiterForAI", &g_bPitchLimiterForAI},
    {"MissionACIcons", &g_bMissionACIcons},
    {"EnableMfdColors", &g_bEnableMfdColors}, // a.s.
    {"EnableMfdSize", &g_bEnableMfdSize}, // a.s.
    {"AIRefuelInComplexAF", &g_bAIRefuelInComplexAF}, // 2002-02-20 S.G.
    {"NewAcmiHud", &g_bNewAcmiHud},
    {"AWACSBackground", &g_bAWACSBackground},
    {"MavFixes", &g_bMavFixes}, // a.s.
    {"LgbFixes", &g_bLgbFixes}, // a.s.
    {"FallingHeadingTape", &g_bFallingHeadingTape},
    {"NewRefuelHelp", &g_bNewRefuelHelp}, // MN
    {"OtherGroundCheck", &g_bOtherGroundCheck}, // MN
    {"Limit2DRadarFight", &g_bLimit2DRadarFight}, // 2002-03-07 S.G.
    {"AdvancedGroundChooseWeapon",
     &g_bAdvancedGroundChooseWeapon}, // 2002-03-09 S.G.
    {"TFRFixes", &g_bTFRFixes}, //MI TFR Fixes
    {"AIGloc", &g_bAIGloc}, // MN
    {"CalibrateTFR_PitchCtrl", &g_bCalibrateTFR_PitchCtrl},
    {"LantDebug", &g_bLantDebug},
    {"UseNewCanEnage", &g_bUseNewCanEnage}, // 2002-03-11 S.G.
    {"MPStartRestricted", &g_bMPStartRestricted},
    {"UseSkillForFlaks", &g_bUseSkillForFlaks}, // 2002-03-12 S.G.
    {"ToggleAAAGunFlag", &g_bToggleAAAGunFlag}, // 2002-03-12 S.G.
    {"UseTankerTrack", &g_bUseTankerTrack}, // 2002-03-13 MN
    {"UseComplexBVRForPlayerAI",
     &g_bUseComplexBVRForPlayerAI}, // 2002-03-13 S.G.
    {"FuelUseVtDot", &g_bFuelUseVtDot}, // 2002-03-14 S.G.
    {"FuelLimitBecauseVtDot", &g_bFuelLimitBecauseVtDot}, // 2002-03-14 S.G.
    {"UseAggresiveIncompleteA2G",
     &g_bUseAggresiveIncompleteA2G}, // 2002-03-22 S.G.
    {"NewPitchLadder", &g_bNewPitchLadder},
    {"AddIngressWP", &g_bAddIngressWP}, // 2002-03-25 MN
    {"TankerWaypoints", &g_bTankerWaypoints}, // 2002-03-25 MN
    {"PutAIToBoom", &g_bPutAIToBoom}, // 2002-03-28 MN
    {"OldStackDump", &g_bOldStackDump}, // 2002-04-01 S.G.
    {"TankerFMFix", &g_bTankerFMFix}, // 2002-04-02 MN
    {"AGRadarFixes", &g_bAGRadarFixes}, //MI 2002-03-28
    {"LookCloserFix", &g_bLookCloserFix}, // 2002-04-05 MN by dpc
    {"AnyWaypointTask", &g_bAnyWaypointTask}, // Wombat778 09-27-2003
    {"FFCenterFix", &g_bFFCenterFix}, // Wombat778 09-29-2003
    {"CockpitAutoScale", &g_bCockpitAutoScale}, // Wombat778 10-06-2003
    {"3DClickableCockpitDebug",
     &g_b3DClickableCockpitDebug}, // Wombat778 10-10-2003
    {"3DRTTCockpitDebug", &g_b3DRTTCockpitDebug}, // Wombat778 10-10-2003
    {"3DClickableCursorChange",
     &g_b3DClickableCursorChange}, // Wombat778 10-15-2003
    {"DEDSpacingFix", &g_bDEDSpacingFix}, // Wombat778 10-17-2003
    {"ReconLatLong", &g_bReconLatLong}, // Wombat778 11-3-2003
    {"RatioHack", &g_bRatioHack}, // Wombat778 11-4-2003
    {"PrecisionWaypoints", &g_bPrecisionWaypoints}, // Wombat778 11-5-2003
    {"SmallerBullseye", &g_bSmallerBullseye}, // Wombat778 11-12-2003
    {"AutoScaleFonts", &g_bAutoScaleFonts}, // Wombat778 12-11-2003
    {"EnableRandomFailures", &g_bEnableRandomFailures}, // Wombat778 12-11-2003
    {"2DPitWingFOVFix", &g_b2DPitWingFOVFix}, // Wombat778 2-25-2003
    {"OldFontTexelFix", &g_bOldFontTexelFix}, // Wombat778 4-01-04
    {"HudWheelStartMax", &g_bHudWheelStartMax}, // Artscout - 2026: start every flight with the HUD SYM wheel at full instead of the saved per-pilot value (default 1)
    {"HudTextTrace", &g_bHudTextTrace}, // Artscout - 2026: DIAGNOSTIC, logs who draws the HUD string "50" (see display.cpp)
    {"HudStrokeFont", &g_bHudStrokeFont}, // Artscout - 2026: BMS-style HUD font from art/ckptart/hudfont (default 1; files absent = stock font)
    {"Filter2DPit", &g_bFilter2DPit}, // Wombat778 3-30-2004
    {"CrackFix", &g_bCrackFix}, // Wombat778 4-02-2004
    {"ResizeUsesResMgr", &g_bResizeUsesResMgr}, // Wombat778 4-14-2004
    {"PadlockHudColor", &g_bPadlockHudColor}, // Wombat778 4-28-2004
    {"CheckFeatureIndex", &g_bCheckFeatureIndex}, // Wombat778 5-15-2004
    {"MachAsiDial", &g_bMachAsiDial}, // Wombat778 7-9-2004
    {"New2DTrackIR", &g_bNew2DTrackIR}, // Wombat778 11-15-2004
    {"Sync2D3DPit", &g_bSync2D3DPit}, // Wombat778 11-17-2004
    {"HudFlir", &g_bHudFlir}, // Artscout - 2026: kill switch for the nav FLIR raster in the 3D-pit HUD zone (default 1)
    {"HudFlirDebug", &g_bHudFlirDebug}, // Artscout - 2026: DIAGNOSTIC, the raw HUD FLIR render target in a screen corner (default 0)
    {"Link16Hostile", &g_bLink16Hostile}, // Artscout - 2026: hostile air tracks on the HSD for Link 16 aircraft while an AWACS is up (default 1)
    {"LowBwVoice", &g_bLowBwVoice},
    {"AGTargetWPFix", &g_bAGTargetWPFix}, // 2002-04-06 MN
    {"BombNumLoopOnly",
     &g_bBombNumLoopOnly}, //MI 2002-07-04 fix for missing bombs in CCIP
    {"AlwaysAnisotropic", &g_bAlwaysAnisotropic}, // 2002-04-07 MN
    {"NoAAAEventRecords", &g_bNoAAAEventRecords}, // 2002-04-07 MN
    {"ActivateDebugStuff", &g_bActivateDebugStuff}, // 2002-04-12 MN
    {"ActivateMissileDebug", &g_bActivateMissileDebug}, // FRB
    {"NewSensorPrecision", &g_bNewSensorPrecision},
    {"AGNoBVRWVR", &g_bAGNoBVRWVR},
    {"TO_LDG_LightFix", &g_bTO_LDG_LightFix}, //MI 2002-04-13
    {"AppendToBriefingFile", &g_bAppendToBriefingFile},
    {"DarkHudFix", &g_bDarkHudFix},
    {"RQDFix", &g_bRQDFix}, // MN 2002-04-13
    {"ACPlayerCTDFix", &g_bACPlayerCTDFix},
    {"CheckForMode", &g_bCheckForMode}, // MN 2002-04-14
    {"AllowOverload", &g_bAllowOverload},
    {"UseDefinedGunDomain", &g_bUseDefinedGunDomain}, // 2002-04-17 S.G.
    {"LabelRadialFix", &g_bLabelRadialFix},
    {"LabelShowDistance", &g_bLabelShowDistance},
    {"SetWaypointNumFix",
     &g_bSetWaypointNumFix}, // 2002-04-18 MN a fix from S.G. which he didn't put in because it was not really tested yet..
    {"EmptyFilenameFix", &g_bEmptyFilenameFix},
    {"RebuildbobbleFix", &g_brebuildbobbleFix},
    {"MPFix", &g_bMPFix},
    {"MPFix2", &g_bMPFix2},
    {"MPFix3", &g_bMPFix3},
    {"MPFix4", &g_bMPFix4},
    {"ExitCampSelectFix", &g_bExitCampSelectFix},
    {"CampSavedMenuHack", &g_bCampSavedMenuHack},
    {"EmergencyJettisonFix", &g_bEmergencyJettisonFix},
    {"OldSamActivity",
     &g_bOldSamActivity}, // no LOS check and stuff - just the old code
    {"FireOntheMove", &g_bFireOntheMove},
    {"SAM2D3DHandover", &g_bSAM2D3DHandover},
    {"MavFix2", &g_bMavFix2},
    {"DisableMissileEngGlow",
     &g_bDisableMissleEngGlow}, // MLR 2003/10/11 - get rid of that ugly star
    {"HUDFix", &g_bHUDFix}, //Smeghead 14-Oct-2003
    {"SMSPylonLoadingFix", &g_bSMSPylonLoadingFix}, // MLR 2003/10/16

    // MLR 12/14/2003 -  All these are control in the UI setup now
    //{ "EnableDopplerSound", &g_bEnableDopplerSound}, // MLR 2003/10/17
    //{ "NewEngineSounds" , &g_bNewEngineSounds},      // MLR 2003/11/21
    //{ "SoundHearVMSExternal", &g_bSoundHearVMSExternal}, // MLR 2003/11/23
    //{ "SoundDistanceEffect", &g_bSoundDistanceEffect}, // MLR 2003/11/02

    // { "SoundDynamicAllocate", &g_bSoundDynamicAllocate}, // MLR 11/30/2003 - Allocate DSOund buffers on the fly // MLR 12/3/2003 - Not implemented yet
    {"LargeStrike",
     &g_bLargeStrike}, //TJL 10/24/03 Enables Campaign to generate large strike packages >4 aircraft
    {"TakeoffSound",
     &g_bTakeoffSound}, // TJL 10/26/03 Enables Takeoff.wav in Camp UI. Defaults to off.
    {"Scramble", &g_bScramble}, //TJL 11/02/03 Enable Scramble missions
    {"hudAOA", &g_bhudAOA}, //TJL 11/09/03 Enable HUD AOA indicator
    {"LensFlare", &g_bLensFlare}, //THW 2003-11-10 Toggle Lens Flare
    {"DisableHighFartiles",
     &g_bDisableHighFartiles}, //THW 2003-11-14 Never let the fartiles kick in at high altitudes (default: 1)
    {"noRadStutter",
     &g_bnoRadStutter}, //TJL 11/25/03 Stops 0.5 second stutter on aircraft when in A/G radar.
    {"RollLinkedNWSRudder",
     &g_bRollLinkedNWSRudder}, // ASSOCIATOR 30/11/03 Controls whether the Rudder and NWS are linked to the roll input when on the ground
    {"EnableGRCursorBullseye",
     &g_bEnableGRCursorBullseye}, // ASSOCIATOR 03/12/03: Enables Bullseye cursor in Ground Radar modes
    {"BriefHTML",
     &g_bBriefHTML}, // THW 2003-12-07 Generate Briefing using HTML tags
    // { "EnableFCCSubNavCycle", &g_bEnableFCCSubNavCycle },  // ASSOCIATOR 04/12/03: Enables you to cycle the Nav steerpoint modes modes with the FCC submodes key
    {"RealisticMavTime",
     &g_bRealisticMavTime}, // JPG 7 Dec 03 - Enables realistic Maverick missile gyro spool up time of 3 minutes instead of 5 seconds
    {"newAMRAAMdlz",
     &g_bnewAMRAAMdlz}, // JPG 2 Apr 04 - Enables new AMRAAM DLZ - see above
    {"EnableDisplacementCam", &g_bEnableDisplacementCam}, // Retro 25Dec2003
    {"AntElevKnobFix", &g_bAntElevKnobFix}, // MD -- 20031231: see above
    {"PilotEntertainment", &g_bPilotEntertainment}, // Retro 3Jan2004
    {"RollInertia", &g_bRollInertia}, //TJL 01/06/04 Roll Inertia
    {"ACMIRecordMsgOff",
     &g_bACMIRecordMsgOff}, // JPG 10 Jan 04 Turns off the ACMI RECORDING msg
    {"UseAnalogIdleCutoff",
     &g_bUseAnalogIdleCutoff}, // MD -- 20040209: see above
    {"WeaponPickleDelays", &g_bWeaponPickleDelays}, // MD -- 20040613: see above
    {"HsdStptFix", &g_bHsdStptFix}, // MD -- 20040727: see above
    {"F4CommsMTU", &g_bF4CommsMTU}, //  Unz-- MTU swtich with Wombats help
    // { "F4CommsKillPL", &g_bF4CommsKillPL },     //  Booster and Unz to Kill packet loss
    {"UseNew3dpit",
     &g_bUseNew3dpit}, //ATARIBABY Use new 3dpit code - needs new 3d pit model
    {"StartIn3Dpit", &g_bStartIn3Dpit}, // Cobra - start in 3D cockpit
    {"UseNewSmoothing",
     &g_bUseNewSmoothing}, // Retro 21Feb2004, look above for expl.
    {"DisplayAxisValues", &g_bDisplayAxisValues}, // Retro 25Feb2004
    {"WeaponLaunchUsesDrawPointerPos",
     &g_bWeaponLaunchUsesDrawPointerPos}, // MLR 2/19/2004 -
    {"UseNewSmoothing",
     &g_bUseNewSmoothing}, // Retro 21Feb2004, look above for expl.
    {"DisplayAxisValues", &g_bDisplayAxisValues}, // Retro 25Feb2004
    {"WeaponStepToGun", &g_bWeaponStepToGun}, // MLR 3/13/2004 - See above
    {"Turb", &g_bTurb}, //TJL 03/14/04 Turbulence Code
    {"SoundSonicBoom", &g_bSoundSonicBoom},
    {"DisableCommsBorder",
     &g_bDisableCommsBorder}, // ASSO: disable the radio comms menu border
    {"EcmOnHud", &g_bEcmOnHud}, // ASSO:
    {"BrakeOnHud", &g_bBrakeOnHud}, // ASSO:
    {"GearOnHud", &g_bGearOnHud}, // ASSO:
    {"WakeTurbulence", &g_bWakeTurbulence},
    {"DrawWakeTurbulence", &g_bDrawWakeTurbulence},
    {"OldDustTrail", &g_bOldDustTrail}, // Cobra - Use old dust trail sfx
    {"HearThunder", &g_bHearThunder}, // Cobra - Play thunder.wav
    {"HighSFX", &g_bHighSFX}, // Cobra - Switch internal PS effects levels
    {"WaterShader", &g_bWaterShader}, // #12: animated water tiles (D3D11)
    {"CanopyReflect",
     &g_bCanopyReflect}, // #44: view-dependent canopy glass reflection
    {"HudCollimate",
     &g_bHudCollimate}, // HUD collimation (infinite-projection head offset)
    {"Hud3DGlass",
     &g_bHud3DGlass}, // Artscout - 2026 (VR): true optical collimation of HUD symbology (sits at infinity)
    {"GpuTerrain",
     &g_bGpuTerrain}, // Artscout - 2026: #78 Phase 1 -- GPU world-space terrain (real depth) vs CPU screen-space. OFF by default.
    {"TerrainMeshShader",
     &g_bTerrainMeshShader}, // Artscout - 2026: #78 -- mesh-shader terrain off the GPU clipmap (needs SM6.5/MeshShaderTier1 or VK_EXT_mesh_shader). OFF by default.
    {"TerrainMeshDebugTint",
     &g_bTerrainMeshDebugTint}, // Artscout - 2026: #78 -- flat per-LOD tint (no tiles, no lighting) to prove the grid is drawn.
    {"VrWindowsCursor",
     &g_bVrWindowsCursor}, // Artscout - 2026: mirror the live desktop cursor into VR instead of the theater crosshair bitmap.
    {"TerrainMeshCull",
     &g_bTerrainMeshCull}, // Artscout - 2026: #78 -- back-face cull the mesh terrain (OFF until the winding is confirmed; restart to apply).
    {"SensorSceneD3D12",
     &g_bSensorSceneD3D12}, // Artscout - 2026: #DX12 A5 -- render TGP/MAV/LANTIRN sensor 3D scene into the atlas under D3D12 (OFF: stable, symbology only; ON: needs #91 terrain batch).
    {"TerrainConnectors",
     &g_bTerrainConnectors}, // Artscout - 2026: #78 -- single-layer connector LOD tiling (no overlap z-fight/shimmer) vs legacy overlap path. ON by default.
    {"VrControllers",
     &g_bVrControllers}, // Artscout - 2026 (VR controllers): laser-pointer clickable cockpit (VR only). ON by default.
    {"VrControllerModel",
     &g_bVrControllerModel}, // Artscout - 2026 (VR controller model): draw the real controller mesh vs wireframe
    {"VrUseHands",
     &g_bVrUseHands}, // Artscout - 2026 (VR): draw hand/glove meshes instead of the controller model
    {"EnhancedCockpit", &g_bEnhancedCockpit},
    {"CockpitGeometry", &g_bCockpitGeometry},
    {"CockpitAtlasHD", &g_bCockpitAtlasHD},
    {"VrSwitchGroups",
     &g_bVrSwitchGroups}, // Artscout - 2026: collapse multi-position rotaries to one hotspot + cycle
    {"UseD3D12",
     &g_bUseD3D12}, // Artscout - 2026: #DX12 Phase 1 -- bring up D3D12 backend instead of D3D11 (device+present bring-up)
    {"VrModelOpaque",
     &g_bVrModelOpaque}, // Artscout - 2026 (VR model): draw hand/controller mesh solid vs see-through
    {"VrHandSkeleton",
     &g_bVrHandSkeleton}, // Artscout - 2026 (#11): draw the 26-joint finger-tracking skeleton overlay (OFF: solid hands only)
    {"VrControllerRenderModels",
     &g_bVrControllerRenderModels}, // Artscout - 2026 (#11): enable runtime controller render-model XR extensions (OFF: we draw our own meshes)
    {"VrRayFlipH",
     &g_bVrRayFlipH}, // Artscout - 2026 (VR controllers): flip ray horizontal (right axis)
    {"VrRayFlipV",
     &g_bVrRayFlipV}, // Artscout - 2026 (VR controllers): flip ray vertical (up/down axis)
    {"Hud3DGlassClip",
     &g_bHud3DGlassClip}, // Artscout - 2026 (VR): clip collimated HUD to the combiner aperture (depth)
    {"ClipCursorWindowed",
     &g_bClipCursorWindowed}, // Artscout - 2026: confine the cursor to the window in windowed mode
    {"AllHaveIFF", &g_bAllHaveIFF}, // Cobra - Give all a/c IFF interrogator
    {"UseRC135",
     &g_bUseRC135}, // Cobra = FRB - Use the RC-135 for ELINT (radar) ID'ing
    {"FFDBC", &g_bFFDBC},
    {"ExtViewOnGround",
     &g_bExtViewOnGround}, // RAS -5Dec04- allow ext view on ground
    {"UnlimitedAmmo", &g_bUnlimitedAmmo}, //Cobra
    {"AnimPilotHead", &g_bAnimPilotHead}, // Cobra - Animate the pilot's head
    {"UseQuadViews",
     &g_bUseQuadViews}, // Artscout - 2026 (VR): 4-view quad (foveated) config -- experimental
    {"VrEyeLatHeadFrame",
     &g_bVrEyeLatHeadFrame}, // Artscout - 2026: eye offset along the head axis, not appSpace X
    {"VrStereoOffAxis",
     &g_bVrStereoOffAxis}, // Artscout - 2026: true per-view off-axis fov in stereo (0 = old symmetric)
    {"VrStereoSkyOffAxis",
     &g_bVrStereoSkyOffAxis}, // Artscout - 2026: shared vertical off-axis in the base (CPU sky) projection
    {"VrHeadRelIpd",
     &g_bVrHeadRelIpd}, // per-eye IPD along the head's right axis, not the airframe's
    {"VrHeadRelCursorIpd",
     &g_bVrHeadRelCursorIpd}, // VR cursor stereo offset along the head's right axis, not the airframe's
    {"VrHeadRelDisplayIpd",
     &g_bVrHeadRelDisplayIpd}, // RTT display panel stereo offset along the head's right axis, not the airframe's
    {"VrVulkanHeadRelIpd",
     &g_bVrVulkanHeadRelIpd}, // Vulkan multiview: per-view IPD by cameraRot, not ownshipRot (default off)
    {"VrViewInstancing",
     &g_bVrViewInstancing}, // Artscout - 2026: #DX12 п.5 single-pass stereo via view instancing (SM6.1/DXC)
    {"VrVulkanMultiview",
     &g_bVrVulkanMultiview}, // Artscout - 2026: #107 grouped Vulkan multiview VR (opt-in)
    {"VrD3D12ViCockpit",
     &g_bVrD3D12ViCockpit}, // Artscout - 2026: #107 D3D12 view-instanced 3D cockpit (opt-in)
    // Artscout - 2026: the Vulkan validation layers were only settable by
    // rebuilding; they are the tool for hangs, so expose them to the cfg.
    {"VulkanValidation",
     &g_bVulkanValidation}, // KHRONOS layer: object lifetimes, descriptors, API misuse
    {"VulkanSyncValidation",
     &g_bVulkanSyncValidation}, // synchronization validation (slow; names the missing barrier)
    {"VulkanTerrain",
     &g_bVulkanTerrain}, // gate for the GPU terrain under Vulkan
    {"VulkanProfile",
     &g_bVulkanProfile}, // Artscout - 2026: #107 PERF -- cfg "set g_bVulkanProfile 1" (parser strips g_b)
    {"XrTurboMode",
     &g_bXrTurboMode}, // Artscout - 2026: #107 -- OpenXR turbo (background xrWaitFrame pacing)
    {"VrPerEyeSky",
     &g_bVrPerEyeSky}, // Artscout - 2026: #DX12 п.5 quad focus-group off-axis sky (fixes focus contrast)
    {"3DSky",
     &g_b3DSky}, // Artscout - 2026: #96 3D world-space skydome. set g_b3DSky 1 (parser strips g_b -> "3DSky")
    {"D3D12Debug",
     &g_bD3D12Debug}, // Artscout - 2026: arm the D3D12 validation layer in ANY build (diagnostics; costs perf)
    {"XrMirror",
     &g_bXrMirror}, // Artscout - 2026 (VR): mirror rendered eye(s) to the desktop window (RenderDoc/screenshots)
    {"VrRttWorldCam",
     &g_bVrRttWorldCam}, // Artscout - 2026 (VR #61): RTT display quads in real cockpit-world frame (depth)
    {NULL, NULL}};

static ConfigOption<int> IntOpts[] = {
    {"Hmcs", &g_nHmcs}, // Artscout - 2026: JHMCS 0 off, 1 HMS-flagged aircraft, 2 all aircraft
    {"HmcsLevel", &g_nHmcsLevel}, // Artscout - 2026: HMCS knob at launch: 0 off, 1 dim .. 3 bright
    {"ThrottleMode", &g_nThrottleMode},
    {"TileActivatePerFrame",
     &g_nTileActivatePerFrame}, // #107: terrain texture activations per render (spike budget)
    {"TileActivateMeshPerFrame",
     &g_nTileActivateMeshPerFrame}, // Artscout - 2026: #78 -- same budget for the mesh-shader terrain (no per-tile draws there, so it can afford more).
    {"PilotBreathing",
     &g_nPilotBreathing}, // Artscout - 2026: 0 off, 1 under G, 2 always
    {"SubtitleFont",
     &g_nSubtitleFont}, // Artscout - 2026: radio subtitle font index (bigger = larger glyphs)
    {"ObjZBiasStep",
     &g_nObjZBiasStep}, // Artscout - 2026: depth-bias units per dwzBias bucket
    {"ObjCullMode",
     &g_nObjCullMode}, // Artscout - 2026: object back-face cull 0/1/2 (1 = D3D7 parity -- cull FRONT, the projection reflects)
    {"CampMapTerrainLod",
     &g_nCampMapTerrainLod}, // Artscout - 2026: terrain LOD the campaign map is built from (0 = finest)
    {"CampMapDetailTiles",
     &g_nCampMapDetailTiles}, // Artscout - 2026: decoded ground tiles the detail layer keeps resident
    {"RailTrainSpeed", &g_nRailTrainSpeed}, // Artscout - 2026: km/h
    {"RailTrainDwell", &g_nRailTrainDwell}, // Artscout - 2026: minutes at each end
    {"RailFrontStandoff", &g_nRailFrontStandoff}, // Artscout - 2026: km short of the front
    {"RailRunKm", &g_nRailRunKm}, // Artscout - 2026: longest hub-to-front run
    {"RailRespawnHours", &g_nRailRespawnHours}, // Artscout - 2026: replacement delay
    {"RailTrainLoad", &g_nRailTrainLoad}, // Artscout - 2026: supply + fuel per railhead arrival
    {"RailRailheadKm", &g_nRailRailheadKm}, // Artscout - 2026: delivery radius at the railhead
    {"RailBridgeBindKm", &g_nRailBridgeBindKm}, // Artscout - 2026: bridge objective reach for a rail bridge
    {"RailBridgeMinM", &g_nRailBridgeMinM}, // Artscout - 2026: shortest rail bridge that counts
    {"RailTrackRangeKm", &g_nRailTrackRangeKm}, // Artscout - 2026: track strip draw range
    {"RailTroopMinKm", &g_nRailTroopMinKm}, // Artscout - 2026: shortest trip by rail
    {"RailTroopRoadKph", &g_nRailTroopRoadKph}, // Artscout - 2026: assumed road march speed
    {"RailTroopWalkKm", &g_nRailTroopWalkKm}, // Artscout - 2026: walk to / from the line
    {"RailTroopLoadMin", &g_nRailTroopLoadMin}, // Artscout - 2026: entrain / detrain minutes
    {"RailCutTransloadH", &g_nRailCutTransloadH}, // Artscout - 2026: hours to truck a trainload across a cut
    {"RailCutTransloadPct", &g_nRailCutTransloadPct}, // Artscout - 2026: share of it that crosses
    {"RailTrackDetrainMin", &g_nRailTrackDetrainMin}, // Artscout - 2026: detrain minutes on open track
    {"ProdCutTeam", &g_nProdCutTeam}, // campaign experiment: team whose supply production is cut
    {"AdFollowFront", &g_nAdFollowFront}, // campaign: mobile air defence with air reach up to this many km follows the front (0 = stock)
    {"CaptureNextKm", &g_nCaptureNextKm}, // campaign: an attacker whose target fell takes the best capture target within this many km (0 = stock)
    {"HoldReleaseKm", &g_nHoldReleaseKm}, // campaign: on the offensive, secure/defend holders with no enemy within this many km may attack (0 = stock)
    {"TeamSpotFire", &g_nTeamSpotFire}, // campaign: 1 = a battalion may fire on a ground unit its side has spotted
    {"TargetInRange", &g_nTargetInRange}, // campaign: 1 = a battalion targets an enemy it can shoot before a higher-scoring one out of range
    {"ZoneOfControl", &g_nZoc}, // campaign: 1 = a moving battalion in weapon contact with an enemy battalion stops and fights
    {"ProdCutPct", &g_nProdCutPct}, // ... to this %
    {"SupplyUseMult", &g_nSupplyUseMult}, // campaign: battalion supply used moving and firing, x this
    {"TurnMode", &g_nTurnMode}, // campaign: 1 spent offensives release the other side, 4 offensives shared, 8 allied strike needs fit units (bits)
    {"PortCargoHours", &g_nPortCargoHours}, // campaign experiment: ports produce only after a cargo ship docks
    {"StartSupplyTeam", &g_nStartSupplyTeam}, // campaign: team that starts short of supply
    {"StartSupplyPct", &g_nStartSupplyPct}, // ... at this %
    {"RailTroopTransferMin", &g_nRailTroopTransferMin}, // Artscout - 2026: line change minutes
    {"RailTroopSavePct", &g_nRailTroopSavePct}, // Artscout - 2026: time rail must save
    {"RailTroopStandoffKm", &g_nRailTroopStandoffKm}, // Artscout - 2026: troop stop distance from the enemy
    {"RailTroopContactKm", &g_nRailTroopContactKm}, // Artscout - 2026: ground foe this close stops a rider
    {"RailTroopTrains", &g_nRailTroopTrains}, // Artscout - 2026: troop trains per side at once
    {"RailWaveTrains", &g_nRailWaveTrains}, // Artscout - 2026: mobilisation trains per side
    {"RailWaveFarKm", &g_nRailWaveFarKm}, // Artscout - 2026: mobilise units farther than this
    {"RailWaveFrontMinKm", &g_nRailWaveFrontMinKm}, // Artscout - 2026: railhead band, near edge
    {"RailWaveFrontMaxKm", &g_nRailWaveFrontMaxKm}, // Artscout - 2026: railhead band, far edge
    {"CloudDepthAlpha", &g_nCloudDepthAlpha}, // Artscout - 2026: cumulus cores write depth above this alpha %
    {"PathDamageCost",
     &g_nPathDamageCost}, // Artscout - 2026: damaged roads/bridges cost more to ROUTE through (0 = stock)
    {"SupplyInterdiction",
     &g_nSupplyInterdiction}, // Artscout - 2026: damage-scaled supply loss per node (0 = stock flat 2%)
    {"SupplyMapThreshold",
     &g_nSupplyMapThreshold}, // Artscout - 2026: traffic needed before a road node is recorded (stock 5)
    {"TerrainMorphPosts",
     &g_nTerrainMorphPosts}, // Artscout - 2026: #78 -- geomorph band width in posts (0/1 = off but watertight).
    {"BillboardMode",
     &g_nBillboardMode}, // Artscout - 2026: 0 = one camera-facing matrix for all sprites (stock), 1 = per-quad basis for clouds, 2 = per-quad for every billboard
    {"TerrainRingRadius",
     &g_nTerrainRingRadius}, // Artscout - 2026: #78 -- fixed LOD ring radius in posts; 0 = track the streamed range.
    {"TerrainSeamFix",
     &g_nTerrainSeamFix}, // Artscout - 2026: ground tile seams: 1 = clamp the terrain sampler, 2 = wrap-corrected gradients, 3 = both (default), 0 = old
    {"VrRayToggle",
     &g_nVrRayToggle}, // Artscout - 2026 (VR hands): -1 auto(by profile) / 0 hold / 1 toggle grip activation

    {"FarLodExtra",
     &g_nFarLodExtra}, // Artscout - 2026 (#79): extra coarse terrain LOD rings (geomorph target for far tiles)
    {"Knee3DFont", &g_nKnee3DFont}, // Artscout - 2026 (3D kneeboard)
    {"KneeNavaidFont", &g_nKneeNavaidFont}, // Artscout - 2026 (NAVAIDS)
    {"WeatherFronts", &g_nWeatherFronts}, // Artscout - 2026 (FRONTS): 0 = one condition everywhere
    {"BattalionReinforceFix", &g_nBattalionReinforceFix},
    {"GtmReservesPerCycle", &g_nGtmReservesPerCycle}, // reserve units the ground AI moves up per cycle (stock 1)
    {"GtmCaptureMaxKm", &g_nGtmCaptureMaxKm}, // capture targets beyond this distance are not offered (0 = stock)
    {"ArtFollowKm", &g_nArtFollowKm}, // with ArtFollowFront: how far a gun looks for a unit to follow (0 = no limit)
    {"CaptureInitiative", &g_nCaptureInitiative}, // initiative per captured objective (stock 5)
    {"AlliedCounterMin", &g_nAlliedCounterMin}, // allied battalions at the front that start a counteroffensive
    {"AlliedCounterRestHours", &g_nAlliedCounterRestH}, // hours between allied counteroffensives
    {"AlliedCounterKm", &g_nAlliedCounterKm}, // how near the front counts, km
    {"CounterAttackInitiative", &g_nCounterAttackInitiative}, // a defending side with this much initiative may counterattack (0 = stock)
    {"StoreCapPct", &g_nStoreCapPct}, // SupplyStocks: store capacity, percent of the class DataRate
    {"StoreFillPct", &g_nStoreFillPct}, // SupplyStocks: refill per production call, percent of capacity
    {"GtmCaptureUnits", &g_nGtmCaptureUnits}, // battalions the ground AI sends at one capture objective per cycle (stock 1)
    {"GtmKeepCaptureStall", &g_nGtmKeepCaptureStall}, // hours a kept attacker may stand still before it is re-tasked
    {"NavalAI", &g_nNavalAI}, // campaign: 1 = ships sortie, patrol and sail port to port, 0 = old behaviour
    {"NavalTactics", &g_nNavalTactics}, // campaign: 1 = active NTM orders (intercept, shore bombardment, carrier standoff), 0 = off (stock)
    {"NavalConvoyRespawnH", &g_nNavalConvoyRespawnH}, // campaign: hours between spawning coastal fuel/supply convoys at rear ports (0 = off)
    {"NavalConvoyLoad", &g_nNavalConvoyLoad}, // campaign: fuel or supply units delivered per full-strength convoy arrival (default 80)
    {"NavalTankerFuel", &g_nNavalTankerFuel}, // fuel per docked sea tanker, scaled by missing refinery output (0 = off)
    {"AmmoLoad", &g_nAmmoLoad}, // campaign (AmmoPools): pool size, % of the rounds the vehicle data lists
    {"AmmoWeight", &g_nAmmoWeight}, // campaign (AmmoPools): supply need per empty pool, % of the unit's vehicles
    {"SimToGridFix", &g_nSimToGridFix}, // campaign: 1 = floor the sim->grid conversion (ground units can move again), 0 = old rounding
    {"OffFuelCheat", &g_nOffFuelCheat}, // campaign: 1 = a ground offensive sets the fuel pools (stock), 0 = it does not
    {"OffSupCheat", &g_nOffSupCheat}, // campaign: 1 = a ground offensive tops up supply/replacements (stock), 0 = it does not
    {"WeaponMaxAlt", &g_nWeaponMaxAlt}, // campaign: 0 = stock, 1 = ground/naval weapons respect WCD MaxAlt vs flights, 2 = except ARO_GA (CAS/BAI/SAD/INT) diving into AAA/MANPADS
    {"CampaignPkgPreRampMins", &g_nCampaignPkgPreRampMins}, // campaign UI: >0 sets new package takeoff to RampStartMinutes + N min from now (0 = stock)
    {"RwrFont", &g_nRwrFont}, // Artscout - 2026 (RWR): -1 = one size below the MFD font, else 0..3
    {"CanopyAttenuation", &g_nCanopyAttenuation}, // Artscout - 2026: extra dB of canopy muffling, 0 = off
    {"PadlockBoxSize", &g_nPadlockBoxSize},
    {"PadlockMode", &g_nPadlockMode},
    {"NumDefaultHatSwitches", &NumHats},
    {"NearLabelLimit", &g_nNearLabelLimit},
    {"percentage_available_aircraft", &g_npercentage_available_aircraft},
    {"minimum_available_aircraft", &g_nminimum_available_aircraft},
    {"MasterServerPort", &g_nMasterServerPort},
    {"MaxVertexSpace", &g_nMaxVertexSpace},
    // { "MinTacanChannel", &g_nMinTacanChannel}, -> Theater definition file
    {"FlightVisualBonus", &g_nFlightVisualBonus},
    {"RelocationWait", &g_nRelocationWait},
    {"LoadoutTimeLimit", &g_nLoadoutTimeLimit},
    {"Year", &g_nYear},
    {"Day", &g_nDay},
    {"AirbaseReloc", &g_nAirbaseReloc},
    {"NoPlayerPlay", &g_nNoPlayerPlay},
    {"DeagTimer", &g_nDeagTimer},
    {"ReagTimer", &g_nReagTimer},
    {"RNESpeed", &g_nRNESpeed},
    {"TargetSpotTimeout", &g_nTargetSpotTimeout},
    {"MaxUIRefresh", &g_nMaxUIRefresh}, // 2002-02-23 S.G.
    {"UnidentifiedInUI", &g_nUnidentifiedInUI}, // 2002-02-24 S.G.
    {"lookAroundWaterTiles", &g_nlookAroundWaterTiles},
    {"FFEffectAutoCenter", &g_nFFEffectAutoCenter},
    {"MPStartTime", &g_nMPStartTime},
    {"LowestSkillForGCI", &g_nLowestSkillForGCI}, // 2002-03-12 S.G.
    {"AIVisualRetentionTime", &g_nAIVisualRetentionTime}, // 2002-03-12 S.G.
    {"AIVisualRetentionSkill", &g_nAIVisualRetentionSkill}, // 2002-03-12 S.G.
    {"MaxSimTimeAcceleration", &g_nMaxSimTimeAcceleration},
    // { "ShowDebugLabels", &g_nShowDebugLabels},// only by .label chatline input
    {"LowDetailFactor", &g_nLowDetailFactor},
    {"NoWPRefuelNeeded", &g_nNoWPRefuelNeeded}, // 2002-03-25 MN
    {"AirbaseCheck", &g_nAirbaseCheck}, // 2002-03-11 MN
    {"FogRenderState", &g_nFogRenderState},
    {"MissileFix", &g_nMissileFix}, // 2002-03-28 MN
    {"SkipWaypointTime", &g_nSkipWaypointTime}, // 2002-04-05 MN
    {"GroundAttackTime", &g_nGroundAttackTime}, // Cobra
    {"SeadAttackTime", &g_nSeadAttackTime}, // Cobra
    {"StrikeAttackTime", &g_nStrikeAttackTime}, // Cobra
    {"CASAttackTime", &g_nCASAttackTime}, // Cobra
    {"AIshootLookShootTime", &g_nAIshootLookShootTime}, // Cobra
    {"GfxFix", &g_nGfxFix}, // 2002-04-06 MN
    {"ATCTaxiOrderFix", &g_nATCTaxiOrderFix}, // 2002-04-08 MN
    {"DFRegenerateFix", &g_nDFRegenerateFix}, // 2002-04-09 MN
    {"BWMaxDeltaTime", &g_nBWMaxDeltaTime}, // 2002-04-12 MN
    {"BWCheckDeltaTime", &g_nBWCheckDeltaTime}, // 2002-04-12 MN
    {"VUMaxDeltaTime", &g_nVUMaxDeltaTime}, // 2002-04-12 MN
    {"HudFlirRes", &g_nHudFlirRes}, // Artscout - 2026: HUD FLIR render target edge, px (default 512, 128..2048)
    {"HitchMs",
     &g_nHitchMs}, // Artscout - 2026: [HITCH] sampler trigger: sample the sim thread's stack while a VR frame has run this many ms (default 40 = spikes only). Set ~14 to profile slow-but-steady frames (samples every 8 ms, up to 6000 lines; 6 samples the whole frame, 14 only its tail). Restart to apply.
    {"WorldShadowRes",
     &g_nWorldShadowRes}, // Artscout - 2026: world shadow map edge in texels (512..8192, default 4096, 64 MB at 4096)
    {"VrEyeOverlap",
     &g_nVrEyeOverlap}, // Artscout - 2026: 1 = overlap the eyes: the CPU does not wait for eye 1's GPU work before recording eye 2 (each eye records into its own command allocator and upload-ring slot; the last eye of the frame still waits). Saves ~1-1.5 ms of CPU per frame when the GPU is mostly idle. 0 = the old wait-per-eye (default). Restart to apply.
    {"VrMsaaSamples", &g_nVrMsaaSamples}, // Artscout - 2026: per-eye VR MSAA, 0 = off (default), 2/4/8. Restart to apply.
    {"UiWidth", &g_nUiWidth}, // Artscout - 2026: menu surface size, 0 = 1024x768
    {"UiFilter", &g_nUiFilter}, // Artscout - 2026: 1 = sharp bilinear menu scaling, 0 = plain
    {"VrUiWidth", &g_nVrUiWidth}, // Artscout - 2026: VR menu layout size, 0 = desktop knobs
    {"VrUiHeight", &g_nVrUiHeight},
    {"UiHeight", &g_nUiHeight},
    {"ACMIOptionsPopupHiResX", &g_nACMIOptionsPopupHiResX},
    {"ACMIOptionsPopupHiResY", &g_nACMIOptionsPopupHiResY},
    {"ACMIOptionsPopupLowResX", &g_nACMIOptionsPopupLowResX},
    {"ACMIOptionsPopupLowResY", &g_nACMIOptionsPopupLowResY},
    {"ChooseBullseyeFix", &g_nChooseBullseyeFix}, // 2002-04-12 MN
    {"SoundSwitchFix", &g_nSoundSwitchFix},
    {"PrintToFile", &g_nPrintToFile},
    {"SessionTimeout", &g_nSessionTimeout},
    {"SessionUpdateRate", &g_nSessionUpdateRate},
    {"MaxInterceptDistance", &g_nMaxInterceptDistance}, // 2002-04-14 MN
    {"TrackIRSampleFreq", &g_nTrackIRSampleFreq}, // Retro 02/10/03
    {"SoundUpdatems", &g_nSoundUpdateMS}, // MLR 03/11/03
    {"NumberOfSubTitles", &g_nNumberOfSubTitles}, // Retro 20Dec2003
    {"SubTitleTTL", &g_nSubTitleTTL}, // Retro 20Dec2003
    // { "Season", &g_nSeason}, //THW 2004-01-02 Select Season (0=Summer/default, 1= Autumn, 2=Winter)
    {"WinAmpInitVolume", &g_nWinAmpInitVolume}, // Retro 3Jan2004
    {"DynamicVoices", &g_nDynamicVoices},
    {"IdleCutoffPad", &g_nIdleCutoffPad}, // MD -- 20040209: see above
    {"SaturationSmall", &g_nSaturationSmall}, // Retro 17Feb2004
    {"SaturationMedium", &g_nSaturationMedium}, // Retro 17Feb2004
    {"SaturationLarge", &g_nSaturationLarge}, // Retro 17Feb2004
    {"DeadzoneSmall", &g_nDeadzoneSmall}, // Retro 17Feb2004
    {"DeadzoneMedium", &g_nDeadzoneMedium}, // Retro 17Feb2004
    {"DeadzoneLarge", &g_nDeadzoneLarge}, // Retro 17Feb2004
    {"DeadzoneHuge", &g_nDeadzoneHuge}, // Retro 17Feb2004
    {"MouseLookSensMax", &g_nMouseLookSensMax}, // Retro 17Feb2004
    {"MouseLookSensMin", &g_nMouseLookSensMin}, // Retro 17Feb2004
    {"MouseWheelSensMax", &g_nMouseWheelSensMax}, // Retro 17Feb2004
    {"MouseWheelSensMin", &g_nMouseWheelSensMin}, // Retro 17Feb2004
    {"KeyPOVSensMax", &g_nKeyPOVSensMax}, // Retro 17Feb2004
    {"KeyPOVSensMin", &g_nKeyPOVSensMin}, // Retro 17Feb2004
    {"3DHeadPanRange",
     &g_n3DHeadPanRange}, // Wombat778 10-23-2003 split expandedheadrange
    {"3DHeadTiltRange",
     &g_n3DHeadTiltRange}, // Wombat778 10-23-2003 split expandedheadrange
    {"6DOFTIR",
     &g_n6DOFTIR}, // Cobra - 0 = TIR Yaw, Pitch and Roll  1 = TIR Yaw, Pitch, Roll, X, Y Z  2 = TIR Yaw, Pitch, Roll and FOV zoom
    {"NewFPSCounter", &g_nNewFPSCounter}, // Wombat778 3-24-2004
    {"ForceCockpitResolution", &g_nForceCockpitResolution}, // Wombat778 4-02-04
    {"Show2DPitErrors", &g_nShow2DPitErrors}, // Wombat778 3-22-2004
    {"MiniDump", &g_nMiniDump}, // Wombat778 5-01-2004
    {"HybridPitModeDelay", &g_nHybridPitModeDelay}, // Wombat778 5-01-2004
    {"MPPowerXmitThreshold",
     &g_nMPPowerXmitThreshold}, // MLR 3/22/2004 - see declaration
    {"TaxiLaunchTime",
     &g_nTaxiLaunchTime}, // Booster 2004/10/12 Taxi takeoff time option
    {"ChatterInterval", &g_nChatterInterval}, // FRB - chatter noise control
    {"SfxLODCutoff", &g_nSfxLODCutoff}, // Cobra - SFX display limits
    {"SfxLODDistCutoff", &g_nSfxLODDistCutoff}, // Cobra - SFX display limits
    {"SfxLODTotCutoff", &g_nSfxLODTotCutoff}, // Cobra - SFX display limits
    {"PSPurgeInterval", &g_nPSPurgeInterval}, // Cobra - PS list purge interval
    {"PSKillFPS", &g_nPSKillFPS}, //Cobra
    {"CriticalPullup",
     &g_nCriticalPullup}, // Cobra - AI ground avoidance full pullup theshold
    {NULL, NULL}};

static ConfigOption<char> StringOpts[] = {
    {"MasterServerName", &g_strMasterServerName[0]},
    {"RailTrainLines", &g_strRailTrainLines[0]}, // Artscout - 2026: routes that get a train
    {"AlliedCounterTeams", &g_strAlliedCounterTeams[0]}, // teams that may use the allied counteroffensive / capture
    {"TeamOffenseBars", &g_strTeamOffenseBars[0]}, // campaign: per-team offensive initiative bars
    {"AirFuelRates", &g_strAirFuelRates[0]}, // campaign: per-team fuel units one aircraft draws per day (with AirFuelDays)
    {"AirliftFuelPct", &g_strAirliftFuelPct[0]}, // campaign: per-team share of the fuel an airlift landing credits
    {"ReinforceHold", &g_strReinforceHold[0]}, // campaign: hold a team's reinforcements until an event
    {"ReinforceForwardTypes", &g_strReinforceForwardTypes[0]}, // campaign: arriving squadrons of these types go to the most forward airbase
    {"RailWaveCountries", &g_strRailWaveCountries[0]}, // Artscout - 2026: countries that mobilise by rail
    {"SoundDevice", &g_strSoundDevice[0]}, // OpenAL output device substring ("" = default)
    {"ServerName", &g_strServerName[0]},
    {"ServerLocation", &g_strServerLocation[0]},
    {"ServerAdmin", &g_strServerAdmin[0]},
    {"ServerAdminEmail", &g_strServerAdminEmail[0]},
    {"VoiceHostIP", &g_strVoiceHostIP[0]},
    {"WorldName", &g_strWorldName[0]},
    {"UiAdaptEdges", &g_strUiAdaptEdges[0]}, // Artscout - 2026: map screens that fill the surface
    {"ScrollUpFunction", &g_strScrollUpFunction[0]}, //Wombat778 10-07-2003
    {"ScrollDownFunction", &g_strScrollDownFunction[0]}, //Wombat778 10-07-2003
    {"MiddleButtonFunction",
     &g_strMiddleButtonFunction[0]}, //Wombat778 10-07-2003
    {"RadioflightCol", &g_strRadioflightCol[0]}, // Retro 27Dec2003
    {"RadiotoPackageCol", &g_strRadiotoPackageCol[0]}, // Retro 27Dec2003
    {"RadioToFromPackageCol",
     &g_strRadioToFromPackageCol[0]}, // Retro 27Dec2003
    {"RadioTeamCol", &g_strRadioTeamCol[0]}, // Retro 27Dec2003
    {"RadioProximityCol", &g_strRadioProximityCol[0]}, // Retro 27Dec2003
    {"RadioWorldCol", &g_strRadioWorldCol[0]}, // Retro 27Dec2003
    {"RadioTowerCol", &g_strRadioTowerCol[0]}, // Retro 27Dec2003
    {"RadioStandardCol", &g_strRadioStandardCol[0]}, // Retro 27Dec2003
    {NULL, NULL}};

static ConfigOption<float> FloatOpts[] = {
    {"EnemyTownPathCost", &g_fEnemyTownPathCost}, // ground routes: cost multiplier through enemy towns (stock 4)
    {"AirFuelDays", &g_fAirFuelDays}, // campaign: days of fuel a squadron holds (0 = stock: air fuel is never tested)
    {"WeatherFrontsPerDay", &g_fWeatherFrontsPerDay}, // Artscout - 2026 (FRONTS)
    {"WeatherNoise", &g_fWeatherNoise}, // Artscout - 2026 (FRONTS)
    {"HmcsHudHalfWidth", &g_fHmcsHudHalfWidth}, // Artscout - 2026: JHMCS HUD blanking box, deg
    {"HmcsHudTop", &g_fHmcsHudTop},
    {"HmcsHudBottom", &g_fHmcsHudBottom},
    {"HmcsScale", &g_fHmcsScale},         // Artscout - 2026: JHMCS symbology size
    {"HmcsTextScale", &g_fHmcsTextScale}, // Artscout - 2026: JHMCS glyph size
    {"HudGainMin", &g_fHudGainMin}, // Artscout - 2026: HUD gain at SYM wheel 0, in daylight (default 0.4)
    {"HudGainMax", &g_fHudGainMax}, // Artscout - 2026: HUD gain at SYM wheel 1, in daylight (default 2.0; 1.0 = old fixed brightness)
    {"HudGainNight", &g_fHudGainNight}, // Artscout - 2026: HUD gain at SYM wheel 1 in the dark (default 2.0; 1.0 = no night boost)
    {"HudFontScale", &g_fHudFontScale}, // Artscout - 2026: HUD stroke font glyph size (default 0.7 of its 12x19 cell)
    {"MipLodBias", &g_fMipLodBias},
    {"BubbleScale", &g_fBubbleScale}, // Artscout - 2026: local-only multiplier on every non-objective sim bubble (default 1; 0.25..8). Costs CPU, not GPU. [BUBBLE] lines in FFDebug.log show the resulting ranges.
    {"FarPlaneKm", &g_fFarPlaneKm}, // Artscout - 2026: world far clip in km (default 85.34 = the old 280000 ft). Also sets the terrain-ring limit, the haze end and the Setup slider reach.
    {"SubtitleX",
     &g_fSubtitleX}, // Artscout - 2026: radio subtitle left edge, viewport NDC (+ = right)
    {"SubtitleY",
     &g_fSubtitleY}, // Artscout - 2026: radio subtitle first line, viewport NDC (+ = up)
    {"SubtitleLineSpacing",
     &g_fSubtitleLineSpacing}, // Artscout - 2026: line pitch, multiples of the font height
    {"SubtitleScale",
     &g_fSubtitleScale}, // Artscout - 2026: subtitle glyph scale, 1.0 = the font's native size
    {"VrFpsQuadX", &g_fVrFpsQuadX}, // Artscout - 2026: VR fps quad, m right
    {"VrFpsQuadY", &g_fVrFpsQuadY}, // Artscout - 2026: VR fps quad, m up
    {"VrFpsQuadDist",
     &g_fVrFpsQuadDist}, // Artscout - 2026: VR fps quad, m in front of the head
    {"VrFpsQuadSize",
     &g_fVrFpsQuadSize}, // Artscout - 2026: VR fps quad height in m at that distance
    {"MenuModelDetail",
     &g_fMenuModelDetail}, // Artscout - 2026: LOD detail for the tacref/loadout model viewer
    {"TerrainCullPad",
     &g_fTerrainCullPad}, // Artscout - 2026: #78 -- terrain cull frustum widened by this fraction of FOV (head-turn margin)
    {"CloudShadowStrength",
     &g_fCloudShadowStrength}, // Artscout - 2026: cumulus shadow darkness (1 = sun dies under a cloud)
    {"PitShadowStrength",
     &g_fPitShadowStrength}, // Artscout - 2026: cockpit shadow darkness (1 = sun dies in shadow, 0 = no darkening)
    {"PitShadowFitReach",
     &g_fPitShadowFitReach}, // Artscout - 2026: cockpit shadow fit box half-size around the eye (0 = old bbox)
    {"MfdGlare",
     &g_fMfdGlare}, // Artscout - 2026: MFD sun-glare veil strength (0 = off)
    {"SunTodTint",
     &g_fSunTodTint}, // Artscout - 2026: sun hue from the TOD table (0 = white sun)
    {"SunTodDimRef",
     &g_fSunTodDimRef}, // Artscout - 2026: sun fades below this TOD light level (0 = off)
    {"ToneMapExposure",
     &g_fToneMapExposure}, // Artscout - 2026: scene exposure into the GT7 curve (1 = scene white on paper white)
    {"HorizonFillerMinAlt",
     &g_fHorizonFillerMinAlt}, // Artscout - 2026: altitude (feet) above which the flat horizon filler is drawn over the dome (it covers a black sliver seen from ~40k ft). Below it the glow-aware dome skirt fills the gap. 0 = always draw it (the old behaviour). Live.
    {"HorizonHazeMatch",
     &g_fHorizonHazeMatch}, // Artscout - 2026: 0..1. How far the GROUND haze (terrain/object fog, the horizon filler, the dome's anchor colour) is pulled toward the SKY haze colour, so the horizon is one colour at dawn/dusk instead of a brown strip under a grey-green sky. 1 (default) = fully matched, 0 = the time-of-day table's own ground haze. Live.
    {"LinearLighting",
     &g_fLinearLighting}, // Artscout - 2026: 0..1. Sum the sun and ambient light in LINEAR light (decode, add, re-encode) and blend that over the old encoded-space sum, for objects and terrain. Deeper, more contrasty shading and a softer terminator; 0 = off (default). The terrain's TerrainLightGain was tuned for 0, so raise it a little (1.4-1.6) with this on. The cockpit keeps its own look. Live.
    {"ObjSpecPowerCap",
     &g_fObjSpecPowerCap}, // Artscout - 2026: cap the Blinn-Phong specular power on objects (0 = no cap). Try 24-48 if roof/glass glints twinkle with head motion. Live.
    {"WorldShadowReach",
     &g_fWorldShadowReach}, // Artscout - 2026: half-width (feet) the world shadow map covers around the camera; 0 = automatic (1.6 x altitude, 3000..36000 ft)
    {"WorldShadowStrength",
     &g_fWorldShadowStrength}, // Artscout - 2026: how much of the sun a full world shadow removes (default 0.85; the sky light still lights it)
    {"TerrainRingScale",
     &g_fTerrainRingScale}, // Artscout - 2026: widen every terrain LOD ring except the last by this factor (default 1 = stock). 2 doubles the posts per ring at the same spacing: the 4 km posts leave the 150 km view, 2 km posts reach ~100 km. Costs data streaming/tile textures and a little CPU; the GPU terrain pass is ~0.1 ms. Capped by the clipmap window (~2.3x). Restart to apply.
    {"VrHmcsQuadHalfFov",
     &g_fVrHmcsQuadHalfFov}, // Artscout - 2026: half-angle (deg) the head-locked HMCS quad covers around the head's forward axis (default 35; symbology beyond it is clipped)
    {"VrHmcsQuadDist",
     &g_fVrHmcsQuadDist}, // Artscout - 2026: distance (m) of the head-locked HMCS quad (default 60, ~infinity; the quad is sized to the half-angle so this does not change what you see)
    {"TerrainLightGain",
     &g_fTerrainLightGain}, // Artscout - 2026: terrain sun-lighting multiplier (default 1.25; 1 = previous, darker look)
    {"CampMapGhostBright", &g_fCampMapGhostBright}, // Artscout - 2026: dim level of a last-known ship icon
    {"CampMapIconMin",
     &g_fCampMapIconMin}, // Artscout - 2026: brightness of a 0%-status objective icon
    {"CpuNearClip",
     &CpuNearClip()}, // Artscout - 2026: CPU near clip in ft for BSPlib/Render3D prims (0.2 = GPU ZNEAR; 1.0 = old)
    {"DisplayNightLevel",
     &g_fDisplayNightLevel}, // Artscout - 2026: RTT display brightness in darkness (1 = never dims)
    {"SeatTravel",
     &g_fSeatTravel}, // Artscout - 2026: seat height travel each way, inches
    {"PitFillScale",
     &g_fPitFillScale}, // Artscout - 2026: scale on the 3D pit's flood/instrument fill (0 = off)
    {"PitFillReach",
     &g_fPitFillReach}, // Artscout - 2026: how far the pit fill reaches from the pilot's eye (model units)
    {"LightSpriteSize",
     &g_fLightSpriteSize}, // Artscout - 2026: dynamic light sprite size multiplier
    {"LightSpriteGain",
     &g_fLightSpriteGain}, // Artscout - 2026: dynamic light sprite brightness multiplier
    {"LightAmbient",
     &g_fLightAmbient}, // Artscout - 2026: scale on each dynamic light's own ambient term (D3D7 matAmbient*lightAmbient)
    {"LightFalloffReach",
     &g_fLightFalloffReach}, // Artscout - 2026: reach multiplier for lamps whose data has no falloff (a1 == 0)
    {"VrSubQuadX",
     &g_fVrSubQuadX}, // #59: subtitle quad horizontal offset (m, + = right)
    {"VrSubQuadY",
     &g_fVrSubQuadY}, // #59: subtitle quad vertical offset (m, + = up)
    {"TerrainOverlapPosts",
     &g_fTerrainOverlapPosts}, // Artscout - 2026 (#78): 0=geomorph-only (no z-fight shimmer), 4=old overlap
    {"CloudMinHeight", &g_fCloudMinHeight}, // JPO
    {"RadarScale", &g_fRadarScale}, // JPO
    {"CursorSpeed", &g_fCursorSpeed}, // JPO
    {"HudFlirTrim", &g_fHudFlirTrim}, // Artscout - 2026: HUD FLIR boresight trim, degrees (default 0)
    {"FlirCooldown", &g_fFlirCooldown}, // Artscout - 2026: FLIR cool-down after the nav pod is powered, seconds (default 600; 0 = none)
    {"HudFlirScale", &g_fHudFlirScale}, // Artscout - 2026: HUD FLIR field-of-view multiplier (default 1)
    {"EcmXmitDegrade", &g_fEcmXmitDegrade}, // Artscout - 2026: fraction of own radar range lost while the ECM pod transmits in XMIT 2 / 3 (default 0.20)
    {"HudCollimateScale",
     &g_fHudCollimateScale}, // Artscout - 2026: tune HUD collimation strength (1.0 = original)
    {"Hud3DGlassTint",
     &g_fHud3DGlassTint}, // Artscout - 2026 (VR): combiner glass plate tint alpha (0 = none)
    {"Hud3DGlassFresnel",
     &g_fHud3DGlassFresnel}, // Artscout - 2026 (VR): grazing-angle glass visibility boost
    {"VrRwrFwd",
     &g_fVrRwrFwd}, // Artscout - 2026 (VR): forward push of the RWR symbology canvas onto the scope
    {"TracerStreak",
     &g_fTracerStreak}, // Artscout - 2026: flat-path cannon tracer streak length (velocity*frameTime mult)
    {"VrTracerStreak",
     &g_fVrTracerStreak}, // Artscout - 2026 (VR): shorter tracer streak in headset (avoids giant-laser look)
    {"VrTracerBright",
     &g_fVrTracerBright}, // Artscout - 2026 (VR): tracer brightness multiplier in headset (0..1)
    {"VrMenuScale",
     &g_fVrMenuScale}, // Artscout - 2026 (VR): center + scale the radio/comms/exit menu in the headset
    {"UiScale", &g_fUiScale}, // Artscout - 2026: menu magnification over UiWidth x UiHeight
    {"VrUiRadius", &g_fVrUiRadius}, // Artscout - 2026: VR menu panel distance, m
    {"VrUiHeightDeg", &g_fVrUiHeightDeg}, // Artscout - 2026: VR menu panel height, degrees
    {"ReconZoomRate", &g_fReconZoomRate}, // Artscout - 2026: recon zoom speed, 0 = stock
    {"MenuScale",
     &g_fMenuScale}, // Artscout - 2026: radio/comms popup menu size on a flat screen, 1.0 = stock
    {"EngineRumbleLevel",
     &g_fEngineRumbleLevel}, // Artscout - 2026: second internal engine layer (rumble) level, 1.0 = authored
    {"VrMenuDist",
     &g_fVrMenuDist}, // Artscout - 2026 (#59 VR menu): head-locked menu quad distance forward (m)
    {"VrMenuHeight",
     &g_fVrMenuHeight}, // Artscout - 2026 (#59 VR menu): head-locked menu quad panel height (m)
    {"Hud3DGlassSize",
     &g_fHud3DGlassSize}, // Artscout - 2026 (VR): glass plate / aperture size vs the HUD canvas
    {"Hud3DGlassTop",
     &g_fHud3DGlassTop}, // Artscout - 2026 (VR): #76 top-edge extent of the glass plate/aperture (pull the top down so the tint doesn't overshoot the frame)
    {"QuadOffAxisX",
     &g_fQuadOffAxisX}, // Artscout - 2026 (VR quad-views): off-axis H sign/scale (1=on, -1=flip, 0=off)
    {"VrViewInstIpdSign",
     &g_fVrViewInstIpdSign}, // Artscout - 2026: #DX12 п.5 per-eye view-matrix IPD sign (flip if eyes swap)
    {"InstantActionFuel",
     &g_fInstantActionFuel}, // Artscout - 2026: IA ownship fuel lbs (lighter = more agile; 0 = full)
    {"SunWarmth",
     &g_fSunWarmth}, // #96 sun disc: 1 = legacy tint (default), 0 = untouched SUN.DDS
    {"SkyDomeRadius",
     &g_fSkyDomeRadius}, // Artscout - 2026: #96 skydome radius (ft)
    {"SkyDomeSunSize",
     &g_fSkyDomeSunSize}, // Artscout - 2026: #96 sun disc size (fraction of radius)
    {"SkyDomeMoonSize",
     &g_fSkyDomeMoonSize}, // Artscout - 2026: #96 moon disc size (fraction of radius)
    {"SkyDomeStarSize",
     &g_fSkyDomeStarSize}, // Artscout - 2026: #96 star quad size (fraction of radius)
    {"SkyMapRotate",
     &g_fSkyMapRotate}, // Artscout - 2026: #96 equirect starmap azimuth rotation (0..1)
    {"SkyMapBright",
     &g_fSkyMapBright}, // Artscout - 2026: #96 starmap brightness multiplier
    {"SkyMapTilt",
     &g_fSkyMapTilt}, // Artscout - 2026: #96 starmap tilt (lifts pole off zenith)
    {"QuadOffAxisY",
     &g_fQuadOffAxisY}, // Artscout - 2026 (VR quad-views): off-axis V sign/scale
    {"VrDisplayIpd",
     &g_fVrDisplayIpd}, // Artscout - 2026 (VR): IPD for RTT display convergence (tune sign/mag)
    {"AsecScale",
     &g_fAsecScale}, // Artscout - 2026 (HUD): bore 262mr ASEC display scale (fit small HUD, no tape overlap)
    {"HudCanvasScale",
     &g_fHudCanvasScale}, // Artscout - 2026 (HUD): widen HUD glass FOV (fixes layout properly)
    {"HorizonFillerExtend",
     &g_fHorizonFillerExtend}, // Artscout - 2026 (horizon): extend sky filler down over fartiles seam
    {"VrCursorMagnet",
     &g_fVrCursorMagnet}, // Artscout - 2026 (VR mouse): magnetic snap-radius multiplier for clickable cockpit
    {"VrCursorOffAxisX",
     &g_fVrCursorOffAxisX}, // Artscout - 2026 (VR mouse): horizontal off-axis undo for focus cursor alignment
    {"VrCursorOffAxisY",
     &g_fVrCursorOffAxisY}, // Artscout - 2026 (VR mouse): vertical off-axis undo for focus cursor alignment
    {"VrDetectBiasX",
     &g_fVrDetectBiasX}, // Artscout - 2026 (VR mouse): horizontal display-pixel bias for clickable-cockpit detection
    {"VrDetectBiasY",
     &g_fVrDetectBiasY}, // Artscout - 2026 (VR mouse): vertical display-pixel bias for clickable-cockpit detection
    {"VrCursorIpd",
     &g_fVrCursorIpd}, // Artscout - 2026 (VR mouse): per-eye IPD parallax scale for depth-correct clickable detection
    {"VrRayRadius",
     &g_fVrRayRadius}, // Artscout - 2026 (VR controllers): laser hit radius = button.dist * this
    {"VrRayReach",
     &g_fVrRayReach}, // Artscout - 2026 (VR controllers): free-cursor reach along the ray (button units)
    {"VrMouseRayX",
     &g_fVrMouseRayX}, // Artscout - 2026 (#58 true 3D mouse): horizontal ray sign/scale (-1 flips)
    {"VrMouseRayY",
     &g_fVrMouseRayY}, // Artscout - 2026 (#58 true 3D mouse): vertical ray sign/scale (-1 flips)
    {"VrMouseRayRadius",
     &g_fVrMouseRayRadius}, // Artscout - 2026 (#58 true 3D mouse): mouse-ray hit radius (button.dist * this)
    {"VrThumbThresh",
     &g_fVrThumbThresh}, // Artscout - 2026 (VR controllers): thumbstick press threshold
    {"VrKnobRepeat",
     &g_fVrKnobRepeatMs}, // Artscout - 2026 (VR controllers): held-thumbstick repeat interval (ms)
    {"VrRayOriginOfs",
     &g_fVrRayOriginOfs}, // Artscout - 2026 (VR controllers): calibration shift of the ray origin along its dir
    {"VrRayPitch",
     &g_fVrRayPitch}, // Artscout - 2026 (VR): tilt the ray direction up/down (deg) to match the finger
    {"VrRayYaw",
     &g_fVrRayYaw}, // Artscout - 2026 (VR): tilt the ray direction left/right (deg)
    {"VrRayOriginUp",
     &g_fVrRayOriginUp}, // Artscout - 2026 (VR): shift ray origin up (button units) to the fingertip
    {"VrRayOriginRight",
     &g_fVrRayOriginRight}, // Artscout - 2026 (VR): shift ray origin right (button units)
    {"VrRayIpd",
     &g_fVrRayIpd}, // Artscout - 2026 (VR controllers): stereo disparity scale for the beam/cross
    {"VrHandYaw", &g_fVrHandYaw},     // Artscout - 2026 (VR hands): wrist twist correction (deg)
    {"VrHandPitch", &g_fVrHandPitch}, // about knuckle line
    {"VrHandRoll", &g_fVrHandRoll},   // about finger axis
    {"VrModelScale",
     &g_fVrModelScale}, // Artscout - 2026 (VR controller model): controller mesh size multiplier
    {"VrModelYaw",
     &g_fVrModelYaw}, // Artscout - 2026 (VR controller model): mesh local yaw (deg)
    {"VrModelPitch",
     &g_fVrModelPitch}, // Artscout - 2026 (VR controller model): mesh local pitch (deg)
    {"VrModelRoll",
     &g_fVrModelRoll}, // Artscout - 2026 (VR controller model): mesh local roll (deg)
    {"VrModelCull",
     &g_fVrModelCull}, // Artscout - 2026 (VR model): 0=no cull, 1=back, 2=front (flip if inside-out)
    {"VrGripThresh",
     &g_fVrGripThresh}, // Artscout - 2026 (VR hands): squeeze threshold for grip activation
    {"VrClenchSpeed",
     &g_fVrClenchSpeed}, // Artscout - 2026 (VR hands): fist clench morph speed (units/sec)
    {"VrIndexTipX",
     &g_fVrIndexTipX}, // Artscout - 2026 (VR hands): index fingertip local point (metres, right hand; left mirrors X)
    {"VrIndexTipY", &g_fVrIndexTipY},
    {"VrIndexTipZ", &g_fVrIndexTipZ},
    {"VrIndexDirX",
     &g_fVrIndexDirX}, // Artscout - 2026 (VR hands): "continue the finger" ray direction (local, right hand)
    {"VrIndexDirY", &g_fVrIndexDirY},
    {"VrIndexDirZ", &g_fVrIndexDirZ},
    {"GpuTerrainSlopeBias",
     &g_fGpuTerrainSlopeBias}, // Artscout - 2026: #78 terrain slope-scaled depth bias (grazing z-fight vs runway/objects)
    {"GpuTerrainDepthBias",
     &g_fGpuTerrainDepthBias}, // Artscout - 2026: #78 terrain constant depth bias
    {"VrCursorMagnetStereo",
     &g_fVrCursorMagnetStereo}, // Artscout - 2026 (#58): plain-stereo (non-quad) snap radius
    {"VrDetectBiasXStereo",
     &g_fVrDetectBiasXStereo}, // Artscout - 2026 (#58): plain-stereo (non-quad) horizontal detect bias
    {"VrDetectBiasXStereoDx12",
     &g_fVrDetectBiasXStereoDx12}, // Artscout - 2026 (VR DX12): stereo horizontal detect bias on the D3D12 path
    {"VrDetectBiasYStereo",
     &g_fVrDetectBiasYStereo}, // Artscout - 2026 (#58): plain-stereo (non-quad) vertical detect bias
    {"VrCursorIpdStereo",
     &g_fVrCursorIpdStereo}, // Artscout - 2026 (#58): plain-stereo (non-quad) IPD parallax scale
    {"MinCloudWeather", &g_fMinCloudWeather}, //JPO
    {"CloudThicknessFactor", &g_fCloudThicknessFactor}, //JPO
    {"DragDilutionFactor", &g_fDragDilutionFactor},
    // { "Latitude", &g_fLatitude}, // is now set by the theater.map readout
    {"dwPorthost", &g_fdwPorthost},
    {"dwPortclient", &g_fdwPortclient},
#if 0
    {"3dlMFDulx", &g_f3dlMFDulx},
    {"3dlMFDuly", &g_f3dlMFDuly},
    {"3dlMFDulz", &g_f3dlMFDulz},
    {"3dlMFDurx", &g_f3dlMFDurx},
    {"3dlMFDury", &g_f3dlMFDury},
    {"3dlMFDurz", &g_f3dlMFDurz},
    {"3dlMFDllx", &g_f3dlMFDllx},
    {"3dlMFDlly", &g_f3dlMFDlly},
    {"3dlMFDllz", &g_f3dlMFDllz},
    {"3drMFDulx", &g_f3drMFDulx},
    {"3drMFDuly", &g_f3drMFDuly},
    {"3drMFDulz", &g_f3drMFDulz},
    {"3drMFDurx", &g_f3drMFDurx},
    {"3drMFDury", &g_f3drMFDury},
    {"3drMFDurz", &g_f3drMFDurz},
    {"3drMFDllx", &g_f3drMFDllx},
    {"3drMFDlly", &g_f3drMFDlly},
    {"3drMFDllz", &g_f3drMFDllz},
#endif
    {"FormationBurnerDistance", &g_fFormationBurnerDistance},
    {"PadlockBreakDistance", &g_fPadlockBreakDistance},
    {"AFRudderRight", &g_fAFRudderRight},
    {"AFRudderLeft", &g_fAFRudderLeft},
    {"AFThrottleDown", &g_fAFThrottleDown},
    {"AFThrottleUp", &g_fAFThrottleUp},
    {"AFAileronLeft", &g_fAFAileronLeft},
    {"AFAileronRight", &g_fAFAileronRight},
    {"AFElevatorDown", &g_fAFElevatorDown},
    {"AFElevatorUp", &g_fAFElevatorUp},
    {"rollStickOffset", &g_frollStickOffset},
    {"pitchStickOffset", &g_fpitchStickOffset},
    {"rudderOffset", &g_frudderOffset},
    {"VisualNormalizeFactor", &g_fVisualNormalizeFactor},
    {"RecoveryAOA", &g_fRecoveryAOA},
    {"clientbwforupdatesmodifyer", &clientbwforupdatesmodifyer},
    {"hostbwforupdatesmodifyer", &hostbwforupdatesmodifyer},
    {"MfdTransparency", &g_fMfdTransparency}, // a.s. begin
    {"MfdRed", &g_fMfdRed},
    {"MfdBlue", &g_fMfdBlue},
    {"MfdGreen", &g_fMfdGreen},
    {"Mfd_p_Size", &g_fMfd_p_Size}, // a.s. end
    {"PullupTime", &g_fPullupTime}, // 2002-02-24 M.N.
    {"GALookAheadTime", &g_fGALookAheadTime}, // Cobra
    {"AIMinAlt", &g_fAIMinAlt}, // Cobra
    {"AIMinWPAlt", &g_fAIMinWPAlt}, // Cobra
    {"GApStickFac", &g_fGApStickFac}, // Cobra
    {"AIHarmMaxRange", &g_fAIHarmMaxRange}, // Cobra
    {"AIJSOWMaxRange", &g_fAIJSOWMaxRange}, // Cobra
    {"AGFlyoutRange", &g_fAGFlyoutRange}, // Cobra
    {"AGSlowFlyoutRange", &g_fAGSlowFlyoutRange}, // Cobra
    {"AGSlowMoverSpeed", &g_fAGSlowMoverSpeed}, // Cobra
    {"AIRefuelRange", &g_fAIRefuelRange}, // 2002-02-28 MN
    {"IdentFactor", &g_fIdentFactor}, // 2002-03-07 S.G.
    {"AIDropStoreLauncherRange", &g_fAIDropStoreLauncherRange}, // 2002-03-08 MN
    {"BiasFactorForFlaks", &g_fBiasFactorForFlaks}, // 2002-03-12 S.G.
    {"TracerAccuracyFactor", &g_fTracerAccuracyFactor}, // 2002-03-12 S.G.
    {"TankerRStick", &g_fTankerRStick}, // 2003-03-13 MN
    {"TankerPStick", &g_fTankerPStick}, // 2003-03-13 MN
    {"TankerTrackFactor", &g_fTankerTrackFactor}, // 2003-03-13 MN
    {"TankerHeadsupDistance", &g_fTankerHeadsupDistance}, // 2003-04-07 MN
    {"TankerBackupDistance", &g_fTankerBackupDistance}, // 2003-04-07 MN
    {"HeadingStabilizeFactor", &g_fHeadingStabilizeFactor}, // 2003-04-07 MN
    {"RocketPitchFactor", &g_fRocketPitchFactor}, // Cobra
    {"RocketPitchCorr", &g_fRocketPitchCorr}, // Cobra
    {"FuelBaseProp", &g_fFuelBaseProp}, // 2002-03-14 S.G.
    {"FuelMultProp", &g_fFuelMultProp}, // 2002-03-14 S.G.
    {"FuelTimeStep", &g_fFuelTimeStep}, // 2002-03-14 S.G.
    {"FuelVtClip", &g_fFuelVtClip}, // 2002-03-14 S.G.
    {"FuelVtDotMult", &g_fFuelVtDotMult}, // 2002-03-14 S.G.
    {"AIRefuelSpeed", &g_fAIRefuelSpeed}, // 2002-03-15 MN
    {"SearchSimTargetFromRangeSqr",
     &g_fSearchSimTargetFromRangeSqr}, // 2002-03-15 S.G.
    {"NukeStrengthFactor", &g_fNukeStrengthFactor}, // 2002-03-22 MN
    {"NukeDamageMod", &g_fNukeDamageMod}, // 2002-03-25 MN
    {"NukeDamageRadius", &g_fNukeDamageRadius}, // 2002-03-25 MN
    {"ClimbRatio", &g_fClimbRatio}, // 2002-03-25 MN
    {"HotNoseAngle", &g_fHotNoseAngle}, // 2002-03-22 S.G.
    {"MaxMARNoIdA", &g_fMaxMARNoIdA}, // 2002-03-22 S.G.
    {"MinMARNoId5kA", &g_fMinMARNoId5kA}, // 2002-03-22 S.G.
    {"MinMARNoId18kA", &g_fMinMARNoId18kA}, // 2002-03-22 S.G.
    {"MinMARNoId28kA", &g_fMinMARNoId28kA}, // 2002-03-22 S.G.
    {"MaxMARNoIdB", &g_fMaxMARNoIdB}, // 2002-03-22 S.G.
    {"MinMARNoId5kB", &g_fMinMARNoId5kB}, // 2002-03-22 S.G.
    {"MinMARNoId18kB", &g_fMinMARNoId18kB}, // 2002-03-22 S.G.
    {"MinMARNoId28kB", &g_fMinMARNoId28kB}, // 2002-03-22 S.G.
    {"MinMARNoIdC", &g_fMinMARNoIdC}, // 2002-03-22 S.G.
    {"WaypointBurnerDelta", &g_fWaypointBurnerDelta}, // 2002-03-28 MN
    {"GroundImpactMod", &g_fGroundImpactMod}, //MI 2002-03-28
    {"BombMissileAltitude", &g_fBombMissileAltitude}, // 2002-03-28 MN
    {"GMTMaxSpeed", &g_fGMTMaxSpeed}, // 2002-04-03 MN
    {"GMTMinSpeed", &g_fGMTMinSpeed}, // 2002-04-03 MN
    {"ReconCameraHalfFOV",
     &g_fReconCameraHalfFOV}, //MI 2002-04-03 Recon camera stuff
    {"ReconCameraOffset",
     &g_fReconCameraOffset}, //MI 2002-04-03 Recon camera stuff
    {"EXPfactor", &g_fEXPfactor}, // 2002-04-05 MN cursor speed reduction in EXP
    {"DBS1factor",
     &g_fDBS1factor}, // 2002-04-05 MN cursor speed reduction in DBS1
    {"DBS2factor",
     &g_fDBS2factor}, // 2002-04-05 MN cursor speed reduction in DBS2
    {"HUDonlySize",
     &g_fHUDonlySize}, // FRB - % Size increase of HUD-Only view (% = decimal)
    {"ePropFactor", &g_fePropFactor}, // 2002-04-05 MN
    {"SunPadlockTimeout", &g_fSunPadlockTimeout}, // 2002-04-06 MN
    {"CarrierStartTolerance", &g_fCarrierStartTolerance},
    {"BombTimeStep", &g_fBombTimeStep}, //MI 2002-04-07 fix for missing bombs
    {"HighDragGravFactor",
     &g_fHighDragGravFactor}, //MI 2002-04-07 externalised var to allow tweaking afterwards
    {"TgtDZFactor",
     &g_fTgtDZFactor}, // MN 2002-04-07 fix for ballistic missiles
    {"SSoffsetManeuverPoints1a",
     &g_fSSoffsetManeuverPoints1a}, // 2002-04-07 S.G.
    {"SSoffsetManeuverPoints1b",
     &g_fSSoffsetManeuverPoints1b}, // 2002-04-07 S.G.
    {"SSoffsetManeuverPoints2a",
     &g_fSSoffsetManeuverPoints2a}, // 2002-04-07 S.G.
    {"SSoffsetManeuverPoints2b",
     &g_fSSoffsetManeuverPoints2b}, // 2002-04-07 S.G.
    {"PinceManeuverPoints1a", &g_fPinceManeuverPoints1a}, // 2002-04-07 S.G.
    {"PinceManeuverPoints1b", &g_fPinceManeuverPoints1b}, // 2002-04-07 S.G.
    {"PinceManeuverPoints2a", &g_fPinceManeuverPoints2a}, // 2002-04-07 S.G.
    {"PinceManeuverPoints2b", &g_fPinceManeuverPoints2b}, // 2002-04-07 S.G.
    {"LethalRadiusModifier", &g_fLethalRadiusModifier}, // 2002-04-14 MN
    {"RAPDistance",
     &g_fRAPDistance}, // 2002-04-18 MN RollAndPull triggering in MissileEngage
    {"MoverVrValue", &g_fMoverVrValue},
    {"MinBwForOtherData", &MinBwForOtherData},
    {"clientbwforupdatesmodifyerMIN", &g_fclientbwforupdatesmodifyerMIN},
    {"clientbwforupdatesmodifyerMAX", &g_fclientbwforupdatesmodifyerMAX},
    {"ReliablemsgwaitMAX", &g_fReliablemsgwaitMAX},
    {"FOVIncrement", &g_fFOVIncrement}, // Wombat778 09-27-2003
    {"MavEXPLevel", &g_fMavEXPLevel}, // Wombat778 09-27-2003
    {"MavFOVLevel", &g_fMavFOVLevel}, // Wombat778 09-27-2003
    {"MouseLookSensitivity", &g_fMouseLookSensitivity}, // Wombat778 10-08-2003
    {"DefaultFOV", &g_fDefaultFOV}, // Wombat778 10-31-2003
    {"HSDSymbolSize", &g_fHSDSymbolSize}, // Wombat778 11-13-2003
    {"TIRMinimumFOV", &g_fTIRMinimumFOV}, // Cobra
    {"TIRMaximumFOV", &g_fTIRMaximumFOV}, // Cobra
    {"MinimumFOV", &g_fMinimumFOV}, // Wombat778 1-15-2004
    {"MaximumFOV", &g_fMaximumFOV}, // Wombat778 10-11-2003
    {"NarrowFOV", &g_fNarrowFOV}, // Wombat778 2-21-2004
    {"WideviewFOV", &g_fWideviewFOV}, // Wombat778 2-21-2004
    {"MeanTimeBetweenFailures",
     &g_fMeanTimeBetweenFailures}, // Wombat778 2-21-2004
    {"JDAMLift", &g_fJDAMLift}, // Wombat778 2-21-2004
    {"AIJSOWmaxRange", &g_fAIJSOWmaxRange}, // Cobra
    {"ButtonScaler", &g_fButtonScaler},
    {"ButtonZScaler", &g_fButtonZScaler},
    {"HybridPitThreshold1", &g_fHybridPitThreshold1}, // Wombat778 11-19-2004
    {"HybridPitThreshold2", &g_fHybridPitThreshold2}, // Wombat778 11-19-2004
    {"TIR2DYawPercentage", &g_fTIR2DYawPercentage}, // Retro 02/10/03
    {"TIR2DPitchPercentage", &g_fTIR2DPitchPercentage}, // Retro 02/10/03
    {"DBS1ScanRateFactor", &g_fDBS1ScanRateFactor}, //JAM 13Oct03
    {"DBS2ScanRateFactor", &g_fDBS2ScanRateFactor}, //JAM 13Oct03
    //{ "SoundDopplerFactor", &g_fSoundDopplerFactor }, // MLR 2003-10-17
    //{ "SoundRolloffFactor", &g_fSoundRolloffFactor }, // MLR 2003-10-18
    //    { "SoundDopplerBlend", &g_fSoundDopplerBlend}, // MLR 12/3/2003 - OBSOLETE

    {"A2GJDAMAlt", &g_fA2GJDAMAlt}, //TJL 10/27/03 Sets AI JDAM attack altitude
    {"A2GJSOWAlt", &g_fA2GJSOWAlt}, //TJL 10/27/03 Sets AI JSOW attack altitude
    {"A2GHarmAlt",
     &g_fA2GHarmAlt}, //TJL 10/27/03 Sets AI HARM attack altitude (all set to SP3 defaults)
    {"A2GAGMAlt", &g_fA2GAGMAlt}, //TJL 10/27/03 Sets AI AGM attack altitude
    {"A2GGBUAlt", &g_fA2GGBUAlt}, //TJL 10/27/03 Sets AI GBU attack altitude
    {"A2GDumbHDAlt",
     &g_fA2GDumbHDAlt}, //TJL 10/27/03 Sets AI Durandal attack altitude
    {"A2GClusterAlt",
     &g_fA2GClusterAlt}, //TJL 10/27/03 Sets AI Cluster Bomb attack altitude
    {"A2GDumbLDAlt",
     &g_fA2GDumbLDAlt}, //TJL 10/27/03 Sets AI Generic attack altitude
    {"A2GGenericBombAlt",
     &g_fA2GGenericBombAlt}, //TJL 10/27/03 Sets AI Generic Bomb attack altitude
    {"A2GGunRocketAlt",
     &g_fA2GGunRocketAlt}, //TJL 10/27/03 Sets AI Gun and Rocket altitude
    {"A2GCameraAlt",
     &g_fA2GCameraAlt}, //TJL 10/27/03 Sets AI BDA/Recon altitude

    {"TexDetailFactor",
     &g_fTexDetailFactor}, ////THW 2003-11-14 Use Higher-Res textures at higher altitudes

    {"ACMIAnimRecordTimer",
     &g_fACMIAnimRecordTimer}, // MLR 3/2/2004 - seconds between recording a/c animation data
    {"dpitStart", &g_fdpitStart}, //Cobra TJL 11/08/04 in 24 hr clock
    {"dpitStop", &g_fdpitStop}, //Cobra TJL 11/08/04 in 24 hr clock
    {"TaxiEarly", &g_fTaxiEarly}, //RAS Amount of seconds to taxi early

    {"Dyn_Head_TiltMul",
     &g_fDyn_Head_TiltMul}, //ATARIBABY externalised 3d pit dynamic head params
    {"Dyn_Head_TiltRndGMul", &g_fDyn_Head_TiltRndGMul},
    {"Dyn_Head_RollMul", &g_fDyn_Head_RollMul},
    {"Dyn_Head_PanMul", &g_fDyn_Head_PanMul},
    {"Dyn_Head_TiltRateMul", &g_fDyn_Head_TiltRateMul},
    {"Dyn_Head_TiltGRateMul", &g_fDyn_Head_TiltGRateMul},
    {"Dyn_Head_RollRate", &g_fDyn_Head_RollRate},
    {"Dyn_Head_PanRate", &g_fDyn_Head_PanRate},

    {"PilotActInterval",
     &g_fPilotActInterval}, //Cobra - Pilot animation act interval (minutes)
    {"PilotHeadMoveRate",
     &g_fPilotHeadMoveRate}, //Cobra - Pilot animation move rate (deg/sec)
    {"3DHeadTilt",
     &g_f3DHeadTilt}, //Cobra - Head tilt when entering the 3D cockpit
    {"3DPitFOV", &g_f3DPitFOV}, //Cobra - FOV when entering the 3D cockpit
    {NULL, NULL}};

void ParseFalcon4Config(FILE *file)
{
    char strLine[0x100];
    char strID[0x100];
    int nIntVal;
    float fFloatVal;
    char strVal[0x100];
    // float nFloatVal;

NextLine:

    while (fgets(strLine, sizeof(strLine) / sizeof(strLine[0]), file))
    {
        if ((strlen(strLine) <= 1) or (strstr(strLine, "//") == strLine))
            continue;

        if (sscanf(strLine, "set %s \"%s\"", strID, &strVal) == 2)
        {
            if (strstr(strID, "g_s") == strID)
            {
                // Integer value
                ConfigOption<char> *pOpts = StringOpts;

                while (pOpts->Name)
                {
                    if (pOpts->CheckID(strID))
                    {
                        char *p = strstr(strLine, "\"") + 1;
                        char *p2 = strstr(p, "\"");

                        if (p2)
                        {
                            // Artscout - 2026: terminate it -- a value shorter than the default
                            // used to keep the default's tail. (Buffers are at least 0x40.)
                            const size_t n = min((size_t)(p2 - p), (size_t)0x3f);
                            strncpy(pOpts->Value, p, n);
                            pOpts->Value[n] = 0;
                        }

                        goto NextLine;
                    }

                    pOpts++;
                }
            }
        }

        if (sscanf(strLine, "set %s %f", strID, &fFloatVal) == 2)
        {
            if (strstr(strID, "g_f") == strID)
            {
                // Boolean value
                ConfigOption<float> *pOpts = FloatOpts;

                while (pOpts->Name)
                {
                    if (pOpts->CheckID(strID))
                    {
                        *pOpts->Value = fFloatVal;
                        goto NextLine;
                    }

                    pOpts++;
                }
            }
        }

        if (sscanf(strLine, "set %s %d", strID, &nIntVal) == 2)
        {
            if (strstr(strID, "g_b") == strID)
            {
                // Boolean value
                ConfigOption<bool> *pOpts = BoolOpts;

                while (pOpts->Name)
                {
                    if (pOpts->CheckID(strID))
                    {
                        *pOpts->Value = nIntVal ? true : false;
                        goto NextLine;
                    }

                    pOpts++;
                }
            }

            else if (strstr(strID, "g_n") == strID)
            {
                // Integer value
                ConfigOption<int> *pOpts = IntOpts;

                while (pOpts->Name)
                {
                    if (pOpts->CheckID(strID))
                    {
                        *pOpts->Value = nIntVal;
                        goto NextLine;
                    }

                    pOpts++;
                }
            }
        }
    }
}

void ReadFalcon4Config()
{
    int nBufLen = 1024;
    char *strAppPath = new char[nBufLen];

    if (not strAppPath)
        return;

    char *strDir = new char[nBufLen];

    if (not strDir)
        return;

    // sprintf(strDir, "%s/FalconBMS.cfg", FalconDataDirectory);
    // sprintf(strDir, "%s/Cobra.cfg", FalconDataDirectory);
    sprintf(strDir, "%s/FFViper.cfg", FalconDataDirectory);
    FILE *file = fopen(strDir, "r");

    if (not file)
    {
        // strcpy(strDir, "FalconBMS.cfg");
        // strcpy(strDir, "Cobra.cfg");
        strcpy(strDir, "FFViper.cfg");
        file = fopen(strDir, "r");
    }

    if (not file)
    {
        // Investigate program directory
        HMODULE Module = ::GetModuleHandle(NULL);

        if (not ::GetModuleFileName(Module, strAppPath, nBufLen))
            return;

        int nAppPathLen = strlen(strAppPath);

        if (nAppPathLen < 2)
            return;

        char *p = &strAppPath[nAppPathLen - 1];

        while (p > strAppPath and *p not_eq '\\' and *p not_eq '/')
            p--; // #104: accept either path separator

        if (p == strAppPath)
            return;

        p++;
        int nDirLen = p - strAppPath;
        memcpy(strDir, strAppPath, nDirLen);
        strDir[nDirLen] = '\0';
        // strcat(strDir, "FalconBMS.cfg");
        strcat(strDir, "FFViper.cfg");
        file = fopen(strDir, "r");
    }

    if (file)
    {
        ParseFalcon4Config(file);
        fclose(file);
    }

    // JB 010104 Second config file overrides the first and can be CRC checked by anti-cheat programs.
    // strcat(strDir, "FalconBMSServer.cfg");
    strcat(strDir, "FFViperServer.cfg");
    file = fopen(strDir, "r");

    if (file)
    {
        ParseFalcon4Config(file);
        fclose(file);
    }

    //JB 010104 Cobra 11/20/04
    /*if ( not g_bwoeir)
    { g_bMLU = false;
      g_bIFF = false;}*/

    // Artscout - 2026: settings that belong to a JSGME mod. JSGME can only add or replace whole files,
    // so a mod cannot edit FFViper.cfg; it drops its own config\mods\<mod name>.cfg instead. Read after
    // FFViper.cfg (a mod's keys win), in name order; disabling the mod removes its file and its keys.
    {
        char pattern[1024];
        sprintf_s(pattern, "%s/config/mods/*.cfg", FalconDataDirectory);
        std::vector<std::string> names;
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);

        if (h not_eq INVALID_HANDLE_VALUE)
        {
            do
            {
                if (not(fd.dwFileAttributes bitand FILE_ATTRIBUTE_DIRECTORY))
                    names.push_back(fd.cFileName);
            }
            while (FindNextFileA(h, &fd));

            FindClose(h);
        }

        std::sort(names.begin(), names.end());

        for (const std::string &n : names)
        {
            char path[1024];
            sprintf_s(path, "%s/config/mods/%s", FalconDataDirectory, n.c_str());
            FILE *mf = fopen(path, "r");

            if (mf)
            {
                ParseFalcon4Config(mf);
                fclose(mf);
            }
        }
    }

    delete[] strDir;
    delete[] strAppPath;

    // Artscout - 2026: the Setup draw-distance sliders used to top out at 80 km unless the game was launched
    // with -G<n> (which just stretches them), while the far plane clips at ~85 km -- so the flag could only
    // ever ask for ground that is never drawn. Derive the slider reach from the far plane instead: the terrain
    // slider is 40 + (6N-2)*10 km at its end, so pick the N whose end sits at the far plane. -G still overrides.
    {
        extern int GraphicSettingMult;
        extern bool GraphicSettingFromArg;
        if (!GraphicSettingFromArg)
        {
            const float steps = ((g_fFarPlaneKm - 40.0f) / 10.0f + 2.0f) / 6.0f;
            int n = (int)(steps + 0.5f);
            GraphicSettingMult = n < 1 ? 1 : (n > 4 ? 4 : n);
        }
    }
}
