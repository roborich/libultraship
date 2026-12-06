#pragma once

// GLSL for the air: how it moves over the ground, drawn into the air map once a world, and read by everything it
// moves (the plants and the mist), so that they all move with the same air

namespace Fast::PostFxShaders {

// Reading the air map. Needs nothing else, so plants' vertex shaders and the fog's preludes can both include it.
static const char* kAirRead = R"(
uniform sampler2D uAirMap;
uniform vec4 uAirRect;  // World x and z of its corner, world units a texel, 1 / its size in world units
uniform vec2 uAirDrift; // How far the steady wind has carried the air along x and z

struct Air {
    vec2 bend;    // How far it leans a plant's tip along x and z, as a share of the plant's height
    vec2 carried; // How far it has carried what drifts in it along x and z
};

Air AirAt(vec2 xz) {
    vec4 a = textureLod(uAirMap, (xz - uAirRect.xy) * uAirRect.w, 0.0);
    return Air(a.xy, uAirDrift + a.zw);
}
)";

// The air map: the air around the camera seen from above. xy = how far it bends plants, zw = how far its gusts have
// carried it on past the steady wind (uAirDrift). WIND_DIR, WIND_GUST, WIND_FLUTTER and WIND_SPEED come from the
// backend (WindShaderDefines), as PostFxWind has them.
static const char* kAirMapFs = R"(
uniform vec4 uAirRect;
uniform float uAirTime;

out vec4 fragColor;

void main() {
    vec2 xz = uAirRect.xy + gl_FragCoord.xy * uAirRect.z;
    // Slow gusts across the field and a faster flutter
    float gust = dot(xz, WIND_DIR.xz) * WIND_GUST.x - uAirTime * WIND_GUST.y;
    float flutter = dot(xz, WIND_FLUTTER.xy) + uAirTime * WIND_FLUTTER.z;
    float bend = sin(gust) * WIND_GUST.z + sin(flutter) * WIND_FLUTTER.w;
    // The air moves at WIND_SPEED for each unit a plant bends on top of the steady wind, so how far it has been carried
    // on is the bend's integral over time
    float push = (cos(gust) * WIND_GUST.z / WIND_GUST.y - cos(flutter) * WIND_FLUTTER.w / WIND_FLUTTER.z) * WIND_SPEED;
    fragColor = vec4(WIND_DIR.xz * bend, WIND_DIR.xz * push);
}
)";

} // namespace Fast::PostFxShaders
