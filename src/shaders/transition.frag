// Bake with /usr/lib/qt6/bin/qsb --qt6 -o transition.frag.qsb transition.frag
#version 440
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float progress;
    int style;
};
layout(binding = 1) uniform sampler2D source;
layout(binding = 2) uniform sampler2D previous;

void main() {
    vec2 uv = qt_TexCoord0;
    float t = progress;
    if (style == 1) {
        // A stable threshold per pixel reveals the incoming picture progressively.
        float threshold = fract(sin(dot(floor(gl_FragCoord.xy), vec2(12.9898,78.233))) * 43758.5453);
        t = step(threshold, progress);
    } else if (style == 2 || style == 3) {
        t = step(style == 2 ? 1.0 - uv.x : uv.x, progress);
    } else if (style == 4 || style == 5) {
        uv.x += style == 4 ? progress : -progress;
        t = float(uv.x >= 1.0 || uv.x < 0.0);
        uv.x = fract(uv.x);
    }
    fragColor = qt_Opacity * mix(texture(previous, uv), texture(source, uv), t);
}
