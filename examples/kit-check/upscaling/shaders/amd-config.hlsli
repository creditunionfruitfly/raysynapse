// Test-host permutation only. Algorithm, callbacks and dispatch entry points
// are included unchanged from the external FidelityFX SDK 2.4.0 source tree.
#define FFX_GPU 1
#define FFX_HLSL 1
#define FFX_HALF 0
#define FFX_SPD_NO_WAVE_OPERATIONS 1
#define FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT 1
#define FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1
#define FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS 0
#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING 0
#define FFX_FSR3UPSCALER_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2
#define FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE 0
#define FFX_FSR3UPSCALER_OPTION_REPROJECT_SAMPLERS_USE_DATA_HALF 0
// No FFX_FSR3UPSCALER_EMBED_ROOTSIG: the host binds its explicit descriptor table.
// INVERTED_DEPTH is supplied by DXC's command line for each of the two variants.
