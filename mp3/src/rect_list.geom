#version 460
// Xenos rectangle lists supply three post-transform vertices. Expand them before
// rasterization, as in gtav-nx's native_rectlist.hlsl. MP3 uses TEXCOORD0..15
// and COLOR0..5, at the same locations on both sides of this stage.
layout(triangles) in;
layout(triangle_strip, max_vertices = 4) out;
#ifndef RECT_TEXCOORDS
#define RECT_TEXCOORDS 22
#endif
layout(location = 0) in vec4 rectIn[][RECT_TEXCOORDS];
layout(location = 0) out vec4 rectOut[RECT_TEXCOORDS];
#if RECT_TEXCOORDS < 16
layout(location = 16) in vec4 colorIn[];
layout(location = 16) out vec4 colorOut;
#endif

bool invalidPosition(vec4 p) {
    return !(p.w > 0.0) || any(isnan(p)) || any(isinf(p));
}

float edgeSquared(vec4 a, vec4 b) {
    vec2 delta = a.xy / a.w - b.xy / b.w;
    return dot(delta, delta);
}

void main() {
    vec4 p = gl_in[0].gl_Position, q = gl_in[1].gl_Position, r = gl_in[2].gl_Position;
    if (invalidPosition(p) || invalidPosition(q) || invalidPosition(r)) return;
    float pq = edgeSquared(p, q), qr = edgeSquared(q, r), rp = edgeSquared(r, p);
    int corner = qr >= rp && qr >= pq ? 0 : (rp >= pq ? 1 : 2);
    int a = (corner + 1) % 3, b = (corner + 2) % 3;

    // Emit the three supplied corners in cyclic order, then the opposite corner.
    // Reusing one emission site lets uam keep all 22 varyings out of scratch memory.
    int vertex = corner;
    bool fourth = false;
    do {
        gl_Position = fourth ? gl_in[a].gl_Position + gl_in[b].gl_Position - gl_in[corner].gl_Position
                             : gl_in[vertex].gl_Position;
        for (int i = 0; i < RECT_TEXCOORDS; ++i) {
            rectOut[i] = fourth ? rectIn[a][i] + rectIn[b][i] - rectIn[corner][i] : rectIn[vertex][i];
        }
#if RECT_TEXCOORDS < 16
        colorOut = fourth ? colorIn[a] + colorIn[b] - colorIn[corner] : colorIn[vertex];
#endif
        EmitVertex();
        if (fourth) break;
        vertex = (vertex + 1) % 3;
        fourth = vertex == corner;
    } while (true);
    EndPrimitive();
}
