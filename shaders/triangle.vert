#version 450
layout(location = 0) out vec3 fragColor;

void main() {
    // Definir posições dos vértices usando gl_VertexIndex
    vec2 positions[3] = vec2[3](
        vec2(-0.5, -0.5),
        vec2( 0.5, -0.5),
        vec2( 0.0,  0.5)
    );
    // Definir cores distintas para cada vértice
    vec3 colors[3] = vec3[3](
        vec3(1.0, 0.0, 0.0), // vermelho
        vec3(0.0, 1.0, 0.0), // verde
        vec3(0.0, 0.0, 1.0)  // azul
    );
    fragColor = colors[gl_VertexIndex];
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
}