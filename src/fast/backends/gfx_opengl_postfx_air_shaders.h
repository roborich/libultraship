#pragma once

// GLSL for the air: how the wind moves it over the ground, drawn into the air map once a world, and how Link stirs it
// around him, stepped into the stir map, both read by everything it moves (the plants and the ground cover), so that
// they all move with the same air

namespace Fast::PostFxShaders {

// Reading the air: the wind's, from the air map, and Link's stirring of it around him, from the stir map. Needs nothing
// else, so plants' vertex shaders and the fog's preludes can both include it. WIND_SPEED comes from the backend.
static const char* kAirRead = R"(
uniform sampler2D uAirMap;
uniform vec4 uAirRect;  // World x and z of its corner, world units a texel, 1 / its size in world units
uniform sampler2D uStirMap;   // xy = how fast Link has set the air moving, zw = how far it has swept what drifts in it
uniform sampler2D uStirChurn; // r = how stirred up he has left the ground cover
uniform vec4 uStirRect;       // As uAirRect
uniform float uStirOn;
uniform vec3 uWindDir;        // The way the wind blows, across the ground
uniform float uWindStrength;  // How hard, 1 at the game's usual speed

struct Air {
    vec2 bend;    // How far it leans a plant's tip along x and z, as a share of the plant's height
    vec2 carried; // How far the gusts have carried what drifts in it along x and z, back and forth as they pass
    vec2 swept;   // ...and how far Link's stirring has swept it on top of that
    float churn;  // How stirred up he has left the ground cover, 0 for settled
};

// A plant leans with air Link sets moving as it does with the wind's, by a share of its height for each WIND_SPEED
const float STIR_BEND = 0.6;
const float STIR_MAX_BEND = 0.9;

Air AirAt(vec2 xz) {
    vec4 a = textureLod(uAirMap, (xz - uAirRect.xy) * uAirRect.w, 0.0);
    Air air = Air(a.xy, a.zw, vec2(0.0), 0.0);
    if (uStirOn > 0.5) {
        // The stir map follows Link, and fades out toward its edges
        vec2 uv = (xz - uStirRect.xy) * uStirRect.w;
        vec2 edge = min(uv, 1.0 - uv);
        float fade = smoothstep(0.0, 0.15, min(edge.x, edge.y));
        if (fade > 0.0) {
            vec4 s = textureLod(uStirMap, uv, 0.0) * fade;
            vec2 bend = s.xy * (STIR_BEND / WIND_SPEED);
            air.bend += bend * min(1.0, STIR_MAX_BEND / max(length(bend), 1e-4));
            air.swept = s.zw;
            air.churn = textureLod(uStirChurn, uv, 0.0).r * fade;
        }
    }
    return air;
}
)";

// The air map: the air around the camera seen from above. xy = how far it bends plants, zw = how far its gusts have
// carried it, back and forth with the plants. The steady wind that carries the fog on is the fog's own (uFogSteady).
// WIND_GUST, WIND_FLUTTER and WIND_SPEED come from the backend (WindShaderDefines), as PostFxWind has them.
static const char* kAirMapFs = R"(
uniform vec4 uAirRect;
uniform vec2 uGustPhase;  // How far the gusts and the flutter have come, radians
uniform vec2 uFlutterDir; // The flutter's pattern, turned with the wind
uniform vec3 uWindDir;
uniform float uWindStrength;

out vec4 fragColor;

void main() {
    vec2 xz = uAirRect.xy + gl_FragCoord.xy * uAirRect.z;
    // Slow gusts across the field and a faster flutter, both as far as the wind is strong
    float gust = dot(xz, uWindDir.xz) * WIND_GUST.x - uGustPhase.x;
    float flutter = dot(xz, uFlutterDir) + uGustPhase.y;
    float bend = (sin(gust) * WIND_GUST.z + sin(flutter) * WIND_FLUTTER.w) * uWindStrength;
    // The air moves at WIND_SPEED for each unit a plant bends, so how far it has been carried is the bend's integral
    // over time. The gusts travel as fast as the wind is strong, so that is the same at any strength.
    float push = (cos(gust) * WIND_GUST.z / WIND_GUST.y - cos(flutter) * WIND_FLUTTER.w / WIND_FLUTTER.z) * WIND_SPEED;
    fragColor = vec4(uWindDir.xz * bend, uWindDir.xz * push);
}
)";

// The stir map: a little fluid around Link that he pushes as he moves and his blade sweeps as he swings, stepped each
// frame. It flows around him, curls into eddies in his wake and settles over a second or two. Its state holds xy = the
// air's velocity, world units a second, and zw = how far it has swept what drifts in it, which settles back more
// slowly; its churn, how stirred up the ground cover is, is carried along with it and settles too.

// Step 1: carry everything along with the air, settle it, keep its swirls turning, and let Link push it
static const char* kStirAdvectFs = R"(
uniform sampler2D uStirPrev;      // The state last frame
uniform sampler2D uStirPrevChurn; // ...and its churn
uniform vec4 uStirRect;           // This frame's: world x and z of its corner, world units a texel, 1 / its size
uniform vec4 uStirPrevRect;       // ...and last frame's
uniform float uStirDt;            // Seconds since it last stepped
uniform float uStirStrength;
uniform vec4 uBody;               // Link: x and z, the radius he pushes the air out to, how much he does
uniform vec2 uBodyVel;            // ...and how fast he moves, world units a second
uniform float uBodyChurn;         // How hard his feet stir up the cover, 0 to 1
uniform float uBlade;             // 1 while his blade sweeps the air, else 0
uniform vec3 uBladeFrom[2];       // Base, then tip, at the start of the tick
uniform vec3 uBladeTo[2];         // ...and at its end
uniform float uFloorY;            // The floor under him
uniform sampler2D uAirMap;        // The air map (kAirMapFs), which carries what Link stirs along with the cover
uniform vec4 uAirRect;            // Its world x and z of its corner, world units a texel, 1 / its size in world units
uniform float uAirCarry;          // World units a second it carries the cover for each unit it bends a plant
uniform vec2 uAirSteady;          // ...and the steady wind, world units a second along x and z

layout(location = 0) out vec4 outState;
layout(location = 1) out vec4 outChurn;

const float TICKS_PER_SECOND = 20.0;
const float VELOCITY_LIFE = 0.9; // Seconds over which the air slows by e
const float SWEPT_LIFE = 3.0;    // ...what it swept settles back
const float CHURN_LIFE = 2.5;    // ...the cover settles
const float VORTICITY = 3.0;     // How strongly swirls are kept turning
const float MAX_SPEED = 400.0;
const float BODY_GRIP = 25.0;    // How quickly the air around Link takes on his speed, per second
const float BODY_WAKE = 1.2;     // His feet stir up the cover out to this many times his radius
const float BLADE_RADIUS = 14.0; // World units around the blade that it drags the air
const float BLADE_DRAG = 0.35;   // Share of the blade's speed the air around it takes on
const float BLADE_GRIP = 40.0;
const float BLADE_REACH = 40.0;  // Height over the floor at which a blade stirs the air at the ground by e less
const float BLADE_CHURN_SPEED = 150.0; // Air this fast off a blade stirs the cover all the way up
const int BLADE_SAMPLES = 6;     // Along its sweep over the tick

bool Inside(vec2 uv) {
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

// Still air past where the map reached last frame
vec4 PrevState(vec2 xz) {
    vec2 uv = (xz - uStirPrevRect.xy) * uStirPrevRect.w;
    return Inside(uv) ? textureLod(uStirPrev, uv, 0.0) : vec4(0.0);
}

float PrevChurn(vec2 xz) {
    vec2 uv = (xz - uStirPrevRect.xy) * uStirPrevRect.w;
    return Inside(uv) ? textureLod(uStirPrevChurn, uv, 0.0).r : 0.0;
}

// How fast the air the cover drifts in carries it at xz: on with the steady wind, and back and forth with the gusts
// that bend the plants (FogCarried)
vec2 Carried(vec2 xz) {
    return uAirSteady + textureLod(uAirMap, (xz - uAirRect.xy) * uAirRect.w, 0.0).xy * uAirCarry;
}

// How fast the air turns at xz
float Curl(vec2 xz) {
    float h = uStirRect.z;
    return (PrevState(xz + vec2(h, 0.0)).y - PrevState(xz - vec2(h, 0.0)).y - PrevState(xz + vec2(0.0, h)).x +
            PrevState(xz - vec2(0.0, h)).x) / (2.0 * h);
}

// A grid this coarse smears its swirls out, so each is nudged around its own center (vorticity confinement)
vec2 Confinement(vec2 xz) {
    float h = uStirRect.z;
    vec2 grad = vec2(abs(Curl(xz + vec2(h, 0.0))) - abs(Curl(xz - vec2(h, 0.0))),
                     abs(Curl(xz + vec2(0.0, h))) - abs(Curl(xz - vec2(0.0, h))));
    float len = length(grad);
    if (len < 1e-5) {
        return vec2(0.0);
    }
    vec2 n = grad / len;
    return VORTICITY * h * Curl(xz) * vec2(n.y, -n.x);
}

// The blade's sweep over the tick near xz: x = how much it drags the air there, yz = the blade's velocity there
vec3 BladeSweep(vec2 xz) {
    vec3 best = vec3(0.0);
    for (int i = 0; i < BLADE_SAMPLES; i++) {
        float s = float(i) / float(BLADE_SAMPLES - 1);
        vec3 base = mix(uBladeFrom[0], uBladeTo[0], s);
        vec3 tip = mix(uBladeFrom[1], uBladeTo[1], s);
        vec2 along = tip.xz - base.xz;
        float a = clamp(dot(xz - base.xz, along) / max(dot(along, along), 1e-3), 0.0, 1.0);
        float dist = length(xz - mix(base.xz, tip.xz, a));
        float height = mix(base.y, tip.y, a) - uFloorY;
        float w = (1.0 - smoothstep(BLADE_RADIUS * 0.5, BLADE_RADIUS, dist)) * exp(-max(height, 0.0) / BLADE_REACH);
        if (w > best.x) {
            vec3 from = mix(uBladeFrom[0], uBladeFrom[1], a);
            vec3 to = mix(uBladeTo[0], uBladeTo[1], a);
            best = vec3(w, (to.xz - from.xz) * TICKS_PER_SECOND);
        }
    }
    return best;
}

void main() {
    vec2 xz = uStirRect.xy + gl_FragCoord.xy * uStirRect.z;
    float dt = uStirDt;
    // What is here now came from upwind, carried by Link's stirring and by the air the cover drifts in
    vec2 here = PrevState(xz).xy;
    vec2 from = xz - (here + Carried(xz)) * dt;
    vec4 state = PrevState(from);
    vec2 vel = state.xy * exp(-dt / VELOCITY_LIFE) + Confinement(xz) * dt;
    vec2 swept = (state.zw + here * dt) * exp(-dt / SWEPT_LIFE);
    float churn = PrevChurn(from) * exp(-dt / CHURN_LIFE);

    // Link carries the air around him along, and it parts around him and curls into his wake
    float body = uBody.w * (1.0 - smoothstep(uBody.z * 0.5, uBody.z * 1.3, length(xz - uBody.xy)));
    vel = mix(vel, uBodyVel * uStirStrength, body * (1.0 - exp(-dt * BODY_GRIP)));
    float feet = uBody.w * (1.0 - smoothstep(uBody.z * 0.5, uBody.z * BODY_WAKE, length(xz - uBody.xy)));
    churn = max(churn, feet * uBodyChurn * uStirStrength);
    if (uBlade > 0.0) {
        vec3 sweep = BladeSweep(xz);
        vec2 drag = sweep.yz * (BLADE_DRAG * uStirStrength);
        vel = mix(vel, drag, sweep.x * (1.0 - exp(-dt * BLADE_GRIP)));
        churn = max(churn, sweep.x * min(length(drag) / BLADE_CHURN_SPEED, 1.0));
    }
    vel *= min(1.0, MAX_SPEED / max(length(vel), 1e-3));
    outState = vec4(vel, swept);
    outChurn = vec4(min(churn, 1.0), 0.0, 0.0, 0.0);
}
)";

// Step 2, twice: the pressure that would keep as much air flowing into each texel as out of it, two Jacobi steps a
// pass, each frame going on from the last frame's
static const char* kStirPressureFs = R"(
uniform sampler2D uStirWork;     // xy = velocity, before step 3
uniform sampler2D uStirPressure; // The pressure so far
uniform vec4 uStirRect;
uniform ivec2 uStirPressureShift; // Texels from this map's corner to the corner of the map the pressure so far is on
uniform float uStirFirst;         // 1 with no pressure so far

out vec4 fragColor;

ivec2 Clamped(ivec2 c) {
    return clamp(c, ivec2(0), textureSize(uStirWork, 0) - 1);
}

// Nothing flows past the map's edges
vec2 Velocity(ivec2 c) {
    bool inside = all(greaterThanEqual(c, ivec2(0))) && all(lessThan(c, textureSize(uStirWork, 0)));
    return inside ? texelFetch(uStirWork, c, 0).xy : vec2(0.0);
}

// How much air flows out of a texel, times its area
float Outflow(ivec2 c) {
    float div = Velocity(c + ivec2(1, 0)).x - Velocity(c - ivec2(1, 0)).x + Velocity(c + ivec2(0, 1)).y -
                Velocity(c - ivec2(0, 1)).y;
    return div * 0.5 * uStirRect.z;
}

float PressureSoFar(ivec2 c) {
    ivec2 q = Clamped(c) + uStirPressureShift;
    bool inside = all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, textureSize(uStirPressure, 0)));
    return uStirFirst < 0.5 && inside ? texelFetch(uStirPressure, q, 0).r : 0.0;
}

float JacobiStep(ivec2 c) {
    c = Clamped(c);
    float around = PressureSoFar(c + ivec2(1, 0)) + PressureSoFar(c - ivec2(1, 0)) + PressureSoFar(c + ivec2(0, 1)) +
                   PressureSoFar(c - ivec2(0, 1));
    return (around - Outflow(c)) * 0.25;
}

void main() {
    ivec2 c = ivec2(gl_FragCoord.xy);
    float around = JacobiStep(c + ivec2(1, 0)) + JacobiStep(c - ivec2(1, 0)) + JacobiStep(c + ivec2(0, 1)) +
                   JacobiStep(c - ivec2(0, 1));
    fragColor = vec4((around - Outflow(c)) * 0.25, 0.0, 0.0, 0.0);
}
)";

// Step 3: the air pushed back by the pressure, so that it flows around Link instead of piling up or thinning out
static const char* kStirProjectFs = R"(
uniform sampler2D uStirWork;
uniform sampler2D uStirWorkChurn;
uniform sampler2D uStirPressure;
uniform vec4 uStirRect;

layout(location = 0) out vec4 outState;
layout(location = 1) out vec4 outChurn;

float Pressure(ivec2 c) {
    return texelFetch(uStirPressure, clamp(c, ivec2(0), textureSize(uStirPressure, 0) - 1), 0).r;
}

void main() {
    ivec2 c = ivec2(gl_FragCoord.xy);
    vec2 grad = vec2(Pressure(c + ivec2(1, 0)) - Pressure(c - ivec2(1, 0)),
                     Pressure(c + ivec2(0, 1)) - Pressure(c - ivec2(0, 1))) / (2.0 * uStirRect.z);
    vec4 state = texelFetch(uStirWork, c, 0);
    outState = vec4(state.xy - grad, state.zw);
    outChurn = texelFetch(uStirWorkChurn, c, 0);
}
)";

} // namespace Fast::PostFxShaders
