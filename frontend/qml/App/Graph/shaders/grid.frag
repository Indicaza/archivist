#version 440

// The floor every graph sits on (GraphGrid.qml): lit from above its centre,
// with minor lines, red major lines and the two axes. Drawn on the GPU, so
// panning, zooming and resizing repaint nothing.

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float ppu;         // pixels per world unit
    vec2 extent;       // the item, in pixels
    vec2 origin;       // world position of the top left corner
    vec4 bounds;       // world rectangle: left, top, right, bottom
    vec4 floorColor;
    vec4 liftColor;
    vec4 edgeColor;
    vec4 minorLine;    // alpha: strength once faded for the zoom
    vec4 majorLine;
    vec4 farLine;
    vec4 axisLine;
    vec4 steps;        // minor, major and far spacing (world); axis width (px)
};

// 1 on a line: `width` pixels wide, on whole pixels so it stays crisp.
float line(float px, float index, float spacing, float from, float width)
{
    float at = floor((index * spacing - from) * ppu + 0.5) + 0.5;
    return step(abs(px - at), width * 0.5);
}

float lattice(vec2 px, vec2 world, float spacing, float skip)
{
    vec2 index = floor(world / spacing + 0.5);
    vec2 on = vec2(line(px.x, index.x, spacing, origin.x, 1.0), line(px.y, index.y, spacing, origin.y, 1.0));
    if (skip > 0.0) {
        // Minor lines leave the major ones' places to them.
        vec2 rest = abs(index - skip * floor(index / skip + 0.5));
        on *= step(vec2(0.5), rest);
    }
    return max(on.x, on.y);
}

void main()
{
    vec2 px = qt_TexCoord0 * extent;
    vec2 world = origin + px / ppu;

    // How far inside the floor this pixel is, in pixels.
    vec2 inside = min(world - bounds.xy, bounds.zw - world) * ppu;
    float within = min(inside.x, inside.y);

    float reach = max(extent.x, extent.y) * 0.75;
    float glow = clamp(1.0 - distance(px, extent * vec2(0.42, 0.36)) / reach, 0.0, 1.0);
    vec3 colour = mix(floorColor.rgb, liftColor.rgb, glow);

    colour = mix(colour, minorLine.rgb, minorLine.a * lattice(px, world, steps.x, floor(steps.y / steps.x + 0.5)));
    colour = mix(colour, majorLine.rgb, majorLine.a * lattice(px, world, steps.y, 0.0));
    colour = mix(colour, farLine.rgb, farLine.a * lattice(px, world, steps.z, 0.0));

    vec2 centre = floor(-origin * ppu + 0.5);
    vec2 away = abs(px - centre);
    float axis = clamp(steps.w * 0.5 + 0.5 - min(away.x, away.y), 0.0, 1.0);
    float mark = clamp(3.1 - length(px - centre), 0.0, 1.0);
    colour = mix(colour, axisLine.rgb, max(axis * axisLine.a, mark * 0.95));

    // The rim of the recess: the floor's edge catches a hairline.
    colour = mix(colour, vec3(1.0), 0.07 * step(within, 1.0));
    colour = mix(edgeColor.rgb, colour, step(0.0, within));

    fragColor = vec4(colour, 1.0) * qt_Opacity;
}
