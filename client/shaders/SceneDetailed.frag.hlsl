// The scene with everything that is off by default: smooth normals, ambient occlusion and the heatmap.
// Even when they are off they slow the shader down, so the usual one is built without them.
#define SCENE_DETAILED 1
#include "Scene.frag.hlsl"
