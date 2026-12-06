// Reprojection of a per-pixel history from the previous frame (ADR 0002), without bindings: the
// Accumulation (pt/reprojection.glsl) and the SVGF History (SvgfTemporal.comp) validate their taps
// with the same rules, and each loads from its own images.

// Direction of the camera ray through an NDC point (no lens: AOVs and reprojection are pinhole).
vec3 CameraRayDirection(mat4 inverseProj, mat4 inverseView, vec2 ndc) {
    vec4 target = inverseProj * vec4(ndc, 1.0, 1.0);
    return vec3(inverseView * vec4(normalize(vec3(target) / target.w), 0.0));
}

// Where worldPos falls in the previous frame, as a bilinear 2x2 footprint in pixel-center space:
// the taps are base + HISTORY_TAPS[k], with weights w[k]. False = behind the previous camera.
const ivec2 HISTORY_TAPS[4] = ivec2[4](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));

bool HistoryFootprint(vec3 worldPos, mat4 prevViewProj, ivec2 size, out ivec2 base, out vec4 w) {
    base = ivec2(0);
    w = vec4(0.0);
    vec4 clipPrev = prevViewProj * vec4(worldPos, 1.0);
    if(clipPrev.w <= 0.0)
        return false;
    vec2 uvPrev = (clipPrev.xy / clipPrev.w) * 0.5 + 0.5;
    // pixel-center space: the integer tap is floor, the weights come from the fraction. Nearest
    // neighbor here made a shimmering grid: the rounding of uvPrev jumps a pixel every frame.
    vec2 uvPix = uvPrev * vec2(size) - 0.5;
    base = ivec2(floor(uvPix));
    vec2 f = uvPix - vec2(base);
    w = vec4((1.0-f.x)*(1.0-f.y), f.x*(1.0-f.y), (1.0-f.x)*f.y, f.x*f.y);
    return true;
}

bool OnScreen(ivec2 p, ivec2 size) {
    return all(greaterThanEqual(p, ivec2(0))) && all(lessThan(p, size));
}

// Is the history tap (normal + depth of the previous frame) the same surface as this pixel? The
// background has a null normal and only needs to have been background before too. The depth in
// history was measured from the previous camera: compare it with the distance expected from there.
bool SameSurface(vec4 ndPrev, bool isBackground, vec3 worldPos, vec3 normal, vec3 prevCameraPos) {
    if(isBackground)
        return dot(ndPrev.rgb, ndPrev.rgb) < 1e-6;
    float expectedPrev = length(worldPos - prevCameraPos);
    bool depthOk = abs(ndPrev.a - expectedPrev) < 0.05 * max(expectedPrev, 1.0);
    bool normalOk = dot(normalize(ndPrev.rgb), normalize(normal)) > 0.9;
    return depthOk && normalOk;
}

bool IsFinite(vec3 v) {
    return !any(isnan(v)) && !any(isinf(v));
}
