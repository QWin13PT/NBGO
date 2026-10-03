#ifndef MGSVCS_DEPTH_HLSLI
#define MGSVCS_DEPTH_HLSLI

// GAME_BUILD: 1.0.15.4
// Scene D32 (texture 2162): reversed-Z VERIFIED — 0 = far/sky, nearer is larger.

static const float kMgsvcsDepthEps = 1e-6;

// Infinite-far reversed-Z: stored d ≈ zNear / viewZ.
float MgsvcsViewZFromRevZ(float d, float zNear)
{
    return zNear / max(d, kMgsvcsDepthEps);
}

float MgsvcsRevZ01(float d)
{
    return saturate(d);
}

#endif
