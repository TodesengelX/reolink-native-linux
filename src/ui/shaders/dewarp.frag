#version 440

// Redraws a fisheye picture in the views of FisheyeView.qml.
//
// The picture is a disc: its middle is where the lens points, and the
// distance from the middle grows evenly with the angle away from there, up
// to 90 degrees at the rim. Every view answers one question for each pixel:
// which direction does it look in? lensPoint() then finds that direction in
// the picture. Directions have x to the right, y up and z along the lens.
// Pixels that look past the rim stay empty.

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(binding = 1) uniform sampler2D source;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    int view;       // FisheyeView.expandType
    vec2 viewSize;  // pixels
    vec4 look0;     // tilt, turn (radians), half height of the view, 1 = turn sideways
    vec4 look1;     // the same for the other tiles of the four-way view
    vec4 look2;
    vec4 look3;
    vec4 prm;       // cylinder: how closed it is, turn; panoramas: turn, 1 = top is the rim;
                    // flat: middle x and y, half width and half height of what is shown
};

const float PI = 3.141592653589793;
const float DISC = 0.45;       // the disc's radius; the picture is 1 wide
const float RING_IN = 0.1;     // the panoramas start here, 20 degrees from the lens axis
const float GAP = 3.0;         // pixels between tiles

const vec4 NOTHING = vec4(0.0);

vec4 pictureAt(vec2 fromMiddle) // y up
{
    vec2 at = vec2(0.5 + fromMiddle.x, 0.5 - fromMiddle.y);
    return at == clamp(at, 0.0, 1.0) ? texture(source, at) : NOTHING;
}

vec4 lensPoint(vec3 dir)
{
    if (dir.z < 0.0)
        return NOTHING;
    float side = length(dir.xy);
    float angle = atan(side, dir.z);
    return pictureAt(side > 0.0 ? dir.xy / side * DISC * angle / (0.5 * PI) : vec2(0.0));
}

vec2 turned(vec2 v, float a)
{
    float c = cos(a), s = sin(a);
    return vec2(c * v.x - s * v.y, s * v.x + c * v.y);
}

// From what the viewer looks at to what the lens saw.
vec3 toLens(vec3 dir, vec4 look)
{
    dir.yz = turned(dir.yz, -look.x);
    if (look.w > 0.5)
        dir.xz = turned(dir.xz, look.y);
    else
        dir.xy = turned(dir.xy, look.y);
    return dir;
}

// at: the pixel's place in its tile, -1 to 1 from top to bottom, wider if
// the tile is wider than high.
vec2 placed(vec2 px, vec2 size)
{
    vec2 fromMiddle = px - 0.5 * size;
    return vec2(fromMiddle.x, -fromMiddle.y) / (0.5 * size.y);
}

// The stereographic view: shapes stay true, and half the world fits in a
// circle of radius 1.
vec4 lookAround(vec2 at, vec4 look)
{
    vec2 s = at * look.z;
    float d = dot(s, s);
    return lensPoint(toLens(vec3(2.0 * s, 1.0 - d) / (1.0 + d), look));
}

// The picture on a glass dome seen from outside; where the near half has
// none, the far half shows through.
vec4 dome(vec2 at, vec4 look)
{
    vec2 s = at * look.z;
    float d = dot(s, s);
    if (d > 1.0)
        return NOTHING;
    float depth = sqrt(1.0 - d);
    vec3 near = toLens(vec3(s, depth), look);
    return lensPoint(near.z >= 0.0 ? near : toLens(vec3(s, -depth), look));
}

vec4 fourTiles(vec2 px)
{
    vec2 tile = 0.5 * (viewSize - GAP);
    bvec2 second = greaterThan(px, 0.5 * viewSize);
    vec2 inTile = px - vec2(second) * (tile + GAP);
    if (any(greaterThan(inTile, tile)))
        return NOTHING;
    vec4 look = second.y ? (second.x ? look3 : look2) : (second.x ? look1 : look0);
    return lookAround(placed(inTile, tile), look);
}

// The ring around the lens axis: around is the angle in the picture, up is
// 0 at the ring's inner edge and 1 at the rim.
vec4 ring(float around, float up)
{
    float r = mix(RING_IN, DISC, up);
    return pictureAt(r * vec2(cos(around), sin(around)));
}

// Half of the ring above the other half, both laid out flat.
vec4 panoramas(vec2 px)
{
    vec2 strip = vec2(viewSize.x, 0.5 * (viewSize.y - GAP));
    bool lower = px.y > 0.5 * viewSize.y;
    if (lower)
        px.y -= strip.y + GAP;
    if (px.y > strip.y)
        return NOTHING;
    vec2 part = px / strip;
    float around = PI * (part.x + (lower ? 1.0 : 0.0));
    return prm.y > 0.5 ? ring(PI - around + prm.x, 1.0 - part.y)
                       : ring(PI + around + prm.x, part.y);
}

// The ring around a drum seen from a little above. Opening the drum bends
// it flat: the same strip on an ever larger circle.
vec4 drum(vec2 at)
{
    float closed = prm.x;
    float radius = 0.8 / closed;
    float lean = radians(20.0) * closed * closed;
    float halfHeight = mix(0.9, 0.6, closed);
    float side = at.x / radius;
    if (abs(side) > 1.0)
        return NOTHING;
    // The line of sight meets the front of the drum, then its back.
    float front = asin(side);
    for (int i = 0; i < 2; ++i) {
        float a = i == 0 ? front : (side < 0.0 ? -PI : PI) - front;
        float toViewer = radius * cos(a) - radius + 0.8;
        float up = (at.y + toViewer * sin(lean)) / cos(lean);
        if (abs(a) <= PI * closed && abs(up) <= halfHeight)
            return ring(prm.y - 0.5 * PI + a / closed, 0.5 + 0.5 * up / halfHeight);
    }
    return NOTHING;
}

// The middle of the disc made straight: every row is stretched until it
// reaches from edge to edge.
vec4 straightened(vec2 part)
{
    vec2 at = prm.xy + vec2(2.0 * part.x - 1.0, 1.0 - 2.0 * part.y) * prm.zw;
    if (any(greaterThan(abs(at), vec2(1.0))))
        return NOTHING;
    float y = 0.75 * DISC * at.y;
    return pictureAt(vec2(at.x * sqrt(DISC * DISC - y * y), y));
}

void main()
{
    vec2 px = qt_TexCoord0 * viewSize;
    vec4 c;
    switch (view) {
    case 1: case 2: case 3: c = lookAround(placed(px, viewSize), look0); break;
    case 4: c = drum(placed(px, viewSize)); break;
    case 5: c = fourTiles(px); break;
    case 6: case 7: c = panoramas(px); break;
    case 8: c = straightened(qt_TexCoord0); break;
    case 9: c = dome(placed(px, viewSize), look0); break;
    default: c = texture(source, qt_TexCoord0);
    }
    fragColor = c * qt_Opacity;
}
