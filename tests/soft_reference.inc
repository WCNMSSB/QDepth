// Analytical reference shared by the Vulkan and OpenGL ES pixel tests.
static float smooth_unit(float t) {
    return t<=0?0:t>=1?1:t*t*(3-2*t);
}

// Signed distance from a foreground step, in input texels. Positive
// distances correspond to the visible virtual background.
static float step_visibility(float d) {
#ifdef Q3_OPEN_FILTER
    // A binomial blur leaves background fractions 0, 1/4, 3/4, 1 at
    // the four texel centres around a step. Interpolate between them.
    float fraction=d<-.5f?.375f+.25f*d:d>.5f?.625f+.25f*d:.5f+.5f*d;
    return smooth_unit(fraction);
#else
    // For the SDK gather, the two interpolated differences keep their
    // 3:4 ratio until the low endpoint reaches the 5 m reference.
    float fraction=(d>1 && d<1.9f)?.75f:.5f+.25f*d;
    return smooth_unit((fraction-.2f)/.6f);
#endif
}
