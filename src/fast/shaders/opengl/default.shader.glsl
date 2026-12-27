@prism(type='fragment', name='Fast3D Fragment Shader', version='1.0.0', description='Ported shader to prism', author='Emill & Prism Team')

@{GLSL_VERSION}

@if(VERTEX_SHADER)
    @{attr} vec4 aVtxPos;

    @for(i in 0..2)
        @if(o_textures[i])
            @{attr} vec2 aTexCoord@{i};
            @{out} vec2 vTexCoord@{i};
            @{update_floats(2)}
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        @{attr} float aTexClampS@{i};
                        @{out} float vTexClampS@{i};
                    @else
                        @{attr} float aTexClampT@{i};
                        @{out} float vTexClampT@{i};
                    @end
                    @{update_floats(1)}
                @end
            @end
        @end
    @end

    @if(o_fog)
        @{attr} vec4 aFog;
        @{out} vec4 vFog;
        @{update_floats(4)}
    @end

    @if(o_grayscale)
        @{attr} vec4 aGrayscaleColor;
        @{out} vec4 vGrayscaleColor;
        @{update_floats(4)}
    @end

    @for(i in 0..o_inputs)
        @if(o_alpha)
            @{attr} vec4 aInput@{i + 1};
            @{out} vec4 vInput@{i + 1};
            @{update_floats(4)}
        @else
            @{attr} vec3 aInput@{i + 1};
            @{out} vec3 vInput@{i + 1};
            @{update_floats(3)}
        @end
    @end

    @if(o_normal_map)
        @{attr} vec3 aFromEye;
        @{out} vec3 vFromEye;
        @{update_floats(3)}
    @end

    @if(o_surface_normal)
        @{attr} vec3 aSurfaceNormal;
        @{out} vec3 vSurfaceNormal;
        @{update_floats(3)}
    @end

    @if(o_motion)
        @{attr} vec3 aPrevPos;
        @{out} vec3 vPrevPos;
        @{out} vec3 vCurPos;
        @{update_floats(3)}
    @end

    void main() {
        @for(i in 0..2)
            @if(o_textures[i])
                vTexCoord@{i} = aTexCoord@{i};
                @for(j in 0..2)
                    @if(o_clamp[i][j])
                        @if(j == 0)
                            vTexClampS@{i} = aTexClampS@{i};
                        @else
                            vTexClampT@{i} = aTexClampT@{i};
                        @end
                    @end
                @end
            @end
        @end
        @if(o_fog)
            vFog = aFog;
        @end
        @if(o_grayscale)
            vGrayscaleColor = aGrayscaleColor;
        @end
        @for(i in 0..o_inputs)
            vInput@{i + 1} = aInput@{i + 1};
        @end
        @if(o_normal_map)
            vFromEye = aFromEye;
        @end
        @if(o_surface_normal)
            vSurfaceNormal = aSurfaceNormal;
        @end
        @if(o_motion)
            vPrevPos = aPrevPos;
            vCurPos = aVtxPos.xyw;
        @end
        gl_Position = aVtxPos;
        @if(opengles)
            gl_Position.z *= 0.3f;
        @end
    }
@else
    @if(core_opengl || opengles)
    layout(location = 0) out vec4 vOutColor;
    // Post-fx G-buffer, only attached while the opaque world draws: a normal map's tilt as a world-space offset
    // along the surface plus its AO, the material map, a lit model's own normal, the normal map's relief, and how far
    // an actor's surface moved across the view since last frame. Zero means the surface has none.
    layout(location = 1) out vec4 vOutNormal;
    layout(location = 2) out vec4 vOutMaterial;
    layout(location = 3) out vec4 vOutSurfaceNormal;
    layout(location = 4) out vec4 vOutRelief;
    layout(location = 5) out vec4 vOutMotion;
    // Post-fx, only attached while the translucent world draws: how far away a surface that hides most of what is
    // behind it lies, as the game's depth buffer may not record it
    layout(location = 6) out vec4 vOutFrontDepth;
    @end

    @for(i in 0..2)
        @if(o_textures[i])
            @{attr} vec2 vTexCoord@{i};
            @for(j in 0..2)
                @if(o_clamp[i][j])
                    @if(j == 0)
                        @{attr} float vTexClampS@{i};
                    @else
                        @{attr} float vTexClampT@{i};
                    @end
                @end
            @end
        @end
    @end

    @if(o_fog) @{attr} vec4 vFog;
    @if(o_grayscale) @{attr} vec4 vGrayscaleColor;
    @if(o_surface_normal) @{attr} vec3 vSurfaceNormal;
    @if(o_motion)
        @{attr} vec3 vPrevPos;
        @{attr} vec3 vCurPos;
    @end

    @for(i in 0..o_inputs)
        @if(o_alpha)
            @{attr} vec4 vInput@{i + 1};
        @else
            @{attr} vec3 vInput@{i + 1};
        @end
    @end

    @if(o_textures[0]) uniform sampler2D uTex0;
    @if(o_textures[1]) uniform sampler2D uTex1;

    @if(o_masks[0]) uniform sampler2D uTexMask0;
    @if(o_masks[1]) uniform sampler2D uTexMask1;

    @if(o_blend[0]) uniform sampler2D uTexBlend0;
    @if(o_blend[1]) uniform sampler2D uTexBlend1;

    @for(i in 0..2)
        @if(o_normal_maps[i])
    uniform sampler2D uTexNormal@{i};
    uniform vec2 uMaterialMirror@{i}; // 1 on each axis the texture mirrors every other repeat
    uniform float uHeightRange@{i};   // How deep its heights reach, of LabPBR's full depth
    uniform float uGapLine@{i};       // Height its lowest texels lie under, where rain gathers first
        @end
        @if(o_specular_maps[i])
    uniform sampler2D uTexSpecular@{i};
        @end
    @end

    @if(o_normal_map)
    @{attr} vec3 vFromEye; // World position relative to the eye

    // How texture coordinates change along the surface, per world unit. Found from how they and the world position
    // change across the screen, so models need no tangents.
    void TextureGradients(vec2 uv, out vec3 gradU, out vec3 gradV) {
        vec3 dp1 = dFdx(vFromEye);
        vec3 dp2 = dFdy(vFromEye);
        vec2 duv1 = dFdx(uv);
        vec2 duv2 = dFdy(uv);
        vec3 n = cross(dp1, dp2);
        vec3 dp2perp = cross(dp2, n);
        vec3 dp1perp = cross(n, dp1);
        float invArea = 1.0 / max(dot(n, n), 1e-30);
        gradU = (dp2perp * duv1.x + dp1perp * duv2.x) * invArea;
        gradV = (dp2perp * duv1.y + dp1perp * duv2.y) * invArea;
    }

    // The size of a texture repeat, in world units. A texture stretched far more one way than the other counts as
    // little larger than its narrow side makes it, or its relief would sink as deep as its long side asks and smear.
    float WorldPerUv(vec3 gradU, vec3 gradV, vec2 size) {
        const float MAX_STRETCH = 2.0;
        float texelU = inversesqrt(max(dot(gradU, gradU), 1e-30)) / size.x;
        float texelV = inversesqrt(max(dot(gradV, gradV), 1e-30)) / size.y;
        float texel = min(sqrt(texelU * texelV), sqrt(MAX_STRETCH) * min(texelU, texelV));
        return texel * sqrt(size.x * size.y);
    }

    @if(o_parallax)
    uniform float uParallaxDepth; // LabPBR's full depth, in texture repeats

    // A world-space move along the surface, in texture coordinates
    vec2 ParallaxShift(vec3 offset, vec3 gradU, vec3 gradV) {
        return vec2(dot(offset, gradU), dot(offset, gradV));
    }

    // The normal maps' heights along a view ray's travel into the surface: for each, its coordinates where the ray
    // enters, how they change across the screen and along the whole travel, the mip level marched, and its share of
    // the travel's depth
    struct ParallaxRelief {
        vec2 uv[2];
        vec2 dx[2];
        vec2 dy[2];
        vec2 shift[2];
        float lod[2];
        float share[2];
    };

    // How far down the heights the point `frac` along the travel lies: 0 at the top, 1 at the deepest
    float ParallaxDepthAt(ParallaxRelief r, float frac) {
        float depth = 0.0;
        @for(i in 0..2)
            @if(o_normal_maps[i])
        depth += r.share[@{i}] * (1.0 - textureLod(uTexNormal@{i}, r.uv[@{i}] + r.shift[@{i}] * frac, r.lod[@{i}]).a);
            @end
        @end
        return depth;
    }

    // The steps a map's march takes to cross about two texels each, at the mip level it is marched at (lod). Where
    // that would take too many, a blurrier level, so thin grooves turn shallower at grazing angles rather than
    // serrated.
    float ParallaxSteps(vec2 size, vec2 shift, vec2 dx, vec2 dy, int maxSteps, out float lod) {
        vec2 dxTexels = dx * size;
        vec2 dyTexels = dy * size;
        lod = max(0.5 * log2(max(max(dot(dxTexels, dxTexels), dot(dyTexels, dyTexels)), 1e-12)), 0.0);
        float texels = length(shift * size);
        lod = max(lod, log2(max(texels / (2.0 * float(maxSteps)), 1e-6)));
        return texels * exp2(-lod) * 0.5;
    }

    // Where along a parallax shift the view ray meets the heights: 0 at the surface, 1 at the deepest. Each map asks
    // for steps by its share of the depth, as a shallow one changes it little between them: a fine layer over a
    // broad one would otherwise take many steps across its texels for little depth. The step that crosses is then
    // halved a few times and interpolated, which lands steep walls in place and keeps gentle slopes smooth.
    float ParallaxCrossing(ParallaxRelief r) {
        const int MAX_STEPS = 48;
        const float MIN_STEPS = 3.0;
        float deepest = 0.0;
        @for(i in 0..2)
            @if(o_normal_maps[i])
        deepest = max(deepest, r.share[@{i}]);
            @end
        @end
        float steps = 0.0;
        @for(i in 0..2)
            @if(o_normal_maps[i])
        if (r.share[@{i}] > 0.0) {
            vec2 size = vec2(textureSize(uTexNormal@{i}, 0));
            float mapSteps = ParallaxSteps(size, r.shift[@{i}], r.dx[@{i}], r.dy[@{i}], MAX_STEPS, r.lod[@{i}]);
            steps = max(steps, mapSteps * r.share[@{i}] / deepest);
        }
            @end
        @end
        float stepFrac = 1.0 / clamp(ceil(steps), MIN_STEPS, float(MAX_STEPS));

        float prevFrac = 0.0;
        float prevDepth = 0.0;
        float frac = 0.0;
        float depth = ParallaxDepthAt(r, 0.0);
        for (int i = 0; i < MAX_STEPS; i++) {
            if (frac >= depth) {
                break;
            }
            prevFrac = frac;
            prevDepth = depth;
            frac += stepFrac;
            depth = ParallaxDepthAt(r, frac);
        }
        if (frac <= 0.0) {
            return 0.0;
        }
        for (int i = 0; i < 3; i++) {
            float mid = 0.5 * (prevFrac + frac);
            float midDepth = ParallaxDepthAt(r, mid);
            if (mid < midDepth) {
                prevFrac = mid;
                prevDepth = midDepth;
            } else {
                frac = mid;
                depth = midDepth;
            }
        }
        float above = prevDepth - prevFrac;
        float below = frac - depth;
        return mix(prevFrac, frac, above / max(above + below, 1e-5));
    }

    // A map's parallax depth, in its texture's repeats. Skipped where it would shift the texture by less than a pixel,
    // and faded out edge-on. Seen at a grazing angle, the walls of deep grooves stretch along the shift into streaks,
    // so past the longest shift the depth eases off instead.
    float ParallaxMapDepth(float depth, vec2 dx, vec2 dy, float facingFade, float tanView) {
        const float MAX_SHIFT = 0.12;
        float pixels = depth / max(max(length(dx), length(dy)), 1e-8);
        float fade = smoothstep(0.5, 2.0, pixels) * facingFade;
        return min(depth * fade, MAX_SHIFT / max(tanView, 1e-6));
    }

    // Parallax occlusion: follows the view ray down into the surface, until it passes below the normal maps' heights
    // (alpha, 255 at the surface). Two textures' heights add up in world units, each by its layer's strength. Returns
    // the ray's travel to there, in world space, which every texture of the surface shifts by.
    vec3 ParallaxOffset(vec3 gradU[2], vec3 gradV[2], vec2 strength) {
        // Screen-space derivatives come first, as they are undefined once a pixel has returned early
        vec3 n = cross(dFdx(vFromEye), dFdy(vFromEye));
        ParallaxRelief r;
        @for(i in 0..2)
            @if(o_normal_maps[i])
        r.uv[@{i}] = vTexCoord@{i};
        r.dx[@{i}] = dFdx(vTexCoord@{i});
        r.dy[@{i}] = dFdy(vTexCoord@{i});
            @end
        @end
        if (uParallaxDepth <= 0.0 || dot(n, n) < 1e-30) {
            return vec3(0.0);
        }
        vec3 v = normalize(vFromEye);
        float facing = abs(dot(v, normalize(n)));
        float facingFade = smoothstep(0.1, 0.25, facing);
        if (facingFade <= 0.0) {
            return vec3(0.0);
        }
        float tanView = sqrt(max(1.0 - facing * facing, 0.0)) / facing;
        // About as deep as any relief is meant to be, which a texture spread over a huge repeat could sink far past
        const float MAX_WORLD_DEPTH = 50.0;
        float worldDepth = 0.0;
        @for(i in 0..2)
            @if(o_normal_maps[i])
        float mapDepth@{i} = uParallaxDepth * uHeightRange@{i} * strength[@{i}];
        float repeat@{i} = WorldPerUv(gradU[@{i}], gradV[@{i}], vec2(textureSize(uTexNormal@{i}, 0)));
        r.share[@{i}] = min(ParallaxMapDepth(mapDepth@{i}, r.dx[@{i}], r.dy[@{i}], facingFade, tanView) * repeat@{i},
                            MAX_WORLD_DEPTH);
        worldDepth += r.share[@{i}];
            @end
        @end
        if (worldDepth <= 0.0) {
            return vec3(0.0);
        }
        vec3 travel = v * (worldDepth / facing);
        @for(i in 0..2)
            @if(o_normal_maps[i])
        r.share[@{i}] /= worldDepth;
        r.shift[@{i}] = ParallaxShift(travel, gradU[@{i}], gradV[@{i}]);
            @end
        @end
        return travel * ParallaxCrossing(r);
    }
    @end

    // Mip levels follow the unshifted coordinates, which change smoothly where parallax steps
    vec4 NormalMapAt(sampler2D map, vec2 uv, vec2 uvRaw) {
        return textureGrad(map, uv, dFdx(uvRaw), dFdy(uvRaw));
    }

    // LabPBR normal map: X right and Y down the image (DirectX), blue is AO. A mirrored repeat shows the image
    // flipped, so its tilt along that axis flips back.
    vec2 NormalMapTilt(vec4 map, vec2 uv, vec2 mirror) {
        return (map.rg * 2.0 - 1.0) * (1.0 - 2.0 * mirror * mod(floor(uv), 2.0));
    }

    // The direction along the surface a texture coordinate grows in
    vec3 GradientDir(vec3 grad) {
        return grad * inversesqrt(max(dot(grad, grad), 1e-30));
    }

    vec4 NormalMapGBuffer(vec4 map, vec2 uv, vec2 mirror, vec3 gradU, vec3 gradV) {
        vec2 xy = NormalMapTilt(map, uv, mirror);
        vec3 offset = GradientDir(gradU) * xy.x + GradientDir(gradV) * xy.y;
        return vec4(clamp(offset * 0.5 + 0.5, 0.0, 1.0), max(map.b, 1.0 / 255.0));
    }

    // Where rain gathers: how far down the map's heights the surface seen lies, from 0 at the top to 1 at the
    // deepest, and the line its gaps lie under
    vec4 ReliefGBuffer(vec4 map, float gapLine) {
        return vec4(1.0 - map.a, gapLine, 0.0, 0.0);
    }

    @if(o_layered_normal)
    // How strongly each of two layered textures' normal maps shows. The layer with the larger share of the color
    // shows whole, the other by its share of that, so the finer layer's detail rides on the broader one's.
    vec2 LayerStrengths(vec2 shares) {
        return shares / max(max(shares.x, shares.y), 1e-6);
    }

    // A normal map's tilt as a slope in world space, which adds up with another's
    vec3 NormalMapSlope(vec4 map, vec2 uv, vec2 mirror, vec3 gradU, vec3 gradV) {
        vec2 xy = NormalMapTilt(map, uv, mirror);
        vec3 tilt = GradientDir(gradU) * xy.x + GradientDir(gradV) * xy.y;
        return tilt * inversesqrt(max(1.0 - dot(xy, xy), 1e-4));
    }

    // Two layers' normal maps as one: their slopes added by strength, and the occlusion of both
    vec4 LayeredNormalGBuffer(vec3 slope0, vec3 slope1, float ao0, float ao1, vec2 strength) {
        vec3 slope = slope0 * strength.x + slope1 * strength.y;
        vec3 offset = slope * inversesqrt(1.0 + dot(slope, slope));
        float ao = mix(1.0, ao0, strength.x) * mix(1.0, ao1, strength.y);
        return vec4(clamp(offset * 0.5 + 0.5, 0.0, 1.0), max(ao, 1.0 / 255.0));
    }

    // Two layers' relief as one, their heights added in world units (depth: each one's deepest, by strength)
    vec4 LayeredReliefGBuffer(vec4 map0, vec4 map1, vec2 depth) {
        float total = depth.x + depth.y;
        if (total <= 0.0) {
            return vec4(0.0);
        }
        float ground = dot(depth, vec2(1.0 - map0.a, 1.0 - map1.a)) / total;
        float gapLine = dot(depth, vec2(uGapLine0, uGapLine1)) / total;
        return vec4(ground, gapLine, 0.0, 0.0);
    }
    @end
    @end

    @if(o_specular_map)
    // LabPBR material map: smoothness, F0 or metal, porosity or subsurface scattering, and emission (0 for none, as
    // uploaded). Smoothness and emission are amounts and filter smoothly. F0 and porosity hold codes, which blending
    // would turn into other materials, so they come from the nearest texel of the nearest mip level.
    vec4 SpecularMapAt(sampler2D map, vec2 uv, vec2 uvRaw) {
        vec2 dx = dFdx(uvRaw);
        vec2 dy = dFdy(uvRaw);
        vec2 size = vec2(textureSize(map, 0));
        vec2 dxTexels = dx * size;
        vec2 dyTexels = dy * size;
        // The level follows the less squeezed axis, as anisotropic filtering does, so a floor seen at a grazing angle
        // keeps its materials apart
        const float MAX_ANISOTROPY_LEVELS = 4.0;
        float lenX = dot(dxTexels, dxTexels);
        float lenY = dot(dyTexels, dyTexels);
        float lodMajor = 0.5 * log2(max(max(lenX, lenY), 1e-12));
        float lodMinor = 0.5 * log2(max(min(lenX, lenY), 1e-12));
        float lod = max(lodMinor, lodMajor - MAX_ANISOTROPY_LEVELS);
        float level = clamp(floor(lod + 0.5), 0.0, floor(log2(max(size.x, size.y))));
        vec2 levelSize = max(floor(size * exp2(-level)), vec2(1.0));
        vec4 amounts = textureGrad(map, uv, dx, dy);
        vec4 codes = textureLod(map, (floor(uv * levelSize) + 0.5) / levelSize, level);
        return vec4(amounts.r, codes.g, codes.b, amounts.a);
    }

    // What the G-buffer holds of the map. Emission moves up a step so that zero there means no material map. LabPBR
    // metals of 238 and up reflect in the texture's own color, which the lit frame no longer has: their code is
    // spread over those values by how bright the texture is.
    vec4 SpecularMapGBuffer(vec4 map, vec3 albedo) {
        const float FIRST_ALBEDO_METAL = 238.0;
        float f0 = map.g;
        if (f0 > (FIRST_ALBEDO_METAL - 0.5) / 255.0) {
            float luma = dot(albedo, vec3(0.2126, 0.7152, 0.0722));
            f0 = (FIRST_ALBEDO_METAL + floor(clamp(luma, 0.0, 1.0) * (255.0 - FIRST_ALBEDO_METAL) + 0.5)) / 255.0;
        }
        return vec4(map.r, f0, map.b, min(map.a, 254.0 / 255.0) + 1.0 / 255.0);
    }

    float SpecularMapEmission(vec4 map) {
        return min(map.a * (255.0 / 254.0), 1.0);
    }

    @if(o_layered_specular)
    // Two layers' material maps as one, by texture 1's share of the color. Smoothness and emission mix; F0 and
    // porosity are codes, taken whole from the layer with the larger share.
    vec4 LayeredSpecularMap(vec4 map0, vec4 map1, float share1) {
        vec4 amounts = mix(map0, map1, share1);
        vec4 codes = share1 > 0.5 ? map1 : map0;
        return vec4(amounts.r, codes.g, codes.b, amounts.a);
    }

    // The color two layers glow in: each texture's own, by how much of the glow is its
    vec3 LayeredGlow(vec3 color0, vec3 color1, vec4 map0, vec4 map1, float share1) {
        float glow0 = (1.0 - share1) * SpecularMapEmission(map0);
        float glow1 = share1 * SpecularMapEmission(map1);
        return (color0 * glow0 + color1 * glow1) / max(glow0 + glow1, 1e-6);
    }
    @end
    @end

    uniform int frame_count;
    uniform float noise_scale;

    @if(o_prim_depth)
    uniform float prim_depth;
    @end

    uniform int texture_width[2];
    uniform int texture_height[2];
    uniform int texture_filtering[2];

    #define TEX_OFFSET(off) @{texture}(tex, texCoord - off / texSize)
    #define WRAP(x, low, high) mod((x)-(low), (high)-(low)) + (low)

    float random(in vec3 value) {
        float random = dot(sin(value), vec3(12.9898, 78.233, 37.719));
        return fract(sin(random) * 143758.5453);
    }

    vec4 fromLinear(vec4 linearRGB){
        bvec3 cutoff = lessThan(linearRGB.rgb, vec3(0.0031308));
        vec3 higher = vec3(1.055)*pow(linearRGB.rgb, vec3(1.0/2.4)) - vec3(0.055);
        vec3 lower = linearRGB.rgb * vec3(12.92);
        return vec4(mix(higher, lower, cutoff), linearRGB.a);
    }

    vec4 filter3point(in sampler2D tex, in vec2 texCoord, in vec2 texSize) {
        vec2 offset = fract(texCoord*texSize - vec2(0.5));
        offset -= step(1.0, offset.x + offset.y);
        vec4 c0 = TEX_OFFSET(offset);
        vec4 c1 = TEX_OFFSET(vec2(offset.x - sign(offset.x), offset.y));
        vec4 c2 = TEX_OFFSET(vec2(offset.x, offset.y - sign(offset.y)));
        return c0 + abs(offset.x)*(c1-c0) + abs(offset.y)*(c2-c0);
    }

    vec4 hookTexture2D(in int id, sampler2D tex, in vec2 uv, in vec2 texSize) {
    @if(o_three_point_filtering)
        if(texture_filtering[id] == @{FILTER_THREE_POINT}) {
            return filter3point(tex, uv, texSize);
        }
    @end
        return @{texture}(tex, uv);
    }

    #define TEX_SIZE(tex) vec2(texture_width[tex], texture_height[tex])

    void main() {
        @if(o_layered)
            // Each texture's share of the combiner's mix of the two, which their maps layer by
            float layerMix = clamp(@{o_layer_share}, 0.0, 1.0);
            vec2 layerShares = vec2(1.0 - layerMix, layerMix);
        @end
        @if(o_normal_map)
            vec3 gradU[2], gradV[2];
            @for(i in 0..2)
                @if(o_textures[i])
                    TextureGradients(vTexCoord@{i}, gradU[@{i}], gradV[@{i}]);
                @end
            @end
            @if(o_layered_normal)
                vec2 layerStrengths = LayerStrengths(layerShares);
            @else
                vec2 layerStrengths = vec2(1.0);
            @end
        @end
        @if(o_parallax)
            vec3 parallaxOffset = ParallaxOffset(gradU, gradV, layerStrengths);
        @end

        @for(i in 0..2)
            @if(o_textures[i])
                @{s = o_clamp[i][0]}
                @{t = o_clamp[i][1]}

                vec2 texSize@{i} = TEX_SIZE(@{i});

                @if(o_parallax)
                    // Every texture of the surface moves with the maps, through its own coordinates
                    vec2 texCoord@{i} = vTexCoord@{i} + ParallaxShift(parallaxOffset, gradU[@{i}], gradV[@{i}]);
                @else
                    vec2 texCoord@{i} = vTexCoord@{i};
                @end

                @if(!s && !t)
                    vec2 vTexCoordAdj@{i} = texCoord@{i};
                @else
                    @if(s && t)
                        vec2 vTexCoordAdj@{i} = clamp(texCoord@{i}, 0.5 / texSize@{i}, vec2(vTexClampS@{i}, vTexClampT@{i}));
                    @elseif(s)
                        vec2 vTexCoordAdj@{i} = vec2(clamp(texCoord@{i}.s, 0.5 / texSize@{i}.s, vTexClampS@{i}), texCoord@{i}.t);
                    @else
                        vec2 vTexCoordAdj@{i} = vec2(texCoord@{i}.s, clamp(texCoord@{i}.t, 0.5 / texSize@{i}.t, vTexClampT@{i}));
                    @end
                @end

                vec4 texVal@{i} = hookTexture2D(@{i}, uTex@{i}, vTexCoordAdj@{i}, texSize@{i});

                @if(o_masks[i])
                    @if(opengles) 
                        vec2 maskSize@{i} = vec2(textureSize(uTexMask@{i}, 0));
                    @else 
                        vec2 maskSize@{i} = textureSize(uTexMask@{i}, 0);
                    @end

                    vec4 maskVal@{i} = hookTexture2D(@{i}, uTexMask@{i}, vTexCoordAdj@{i}, maskSize@{i});

                    @if(o_blend[i])
                        vec4 blendVal@{i} = hookTexture2D(@{i}, uTexBlend@{i}, vTexCoordAdj@{i}, texSize@{i});
                    @else
                        vec4 blendVal@{i} = vec4(0, 0, 0, 0);
                    @end

                    texVal@{i} = mix(texVal@{i}, blendVal@{i}, maskVal@{i}.a);
                @end
            @end
        @end

        // Post-fx G-buffer values are found here, as screen-space derivatives are undefined after a discard
        @for(i in 0..2)
            @if(o_normal_maps[i])
                vec4 normalMap@{i} = NormalMapAt(uTexNormal@{i}, vTexCoordAdj@{i}, vTexCoord@{i});
            @end
            @if(o_specular_maps[i])
                vec4 specularMap@{i} = SpecularMapAt(uTexSpecular@{i}, vTexCoordAdj@{i}, vTexCoord@{i});
            @end
        @end
        @if(o_layered_normal)
            vec4 normalOut = LayeredNormalGBuffer(
                NormalMapSlope(normalMap0, vTexCoordAdj0, uMaterialMirror0, gradU[0], gradV[0]),
                NormalMapSlope(normalMap1, vTexCoordAdj1, uMaterialMirror1, gradU[1], gradV[1]),
                normalMap0.b, normalMap1.b, layerStrengths);
            vec2 layerDepths =
                layerStrengths *
                vec2(uHeightRange0 * WorldPerUv(gradU[0], gradV[0], vec2(textureSize(uTexNormal0, 0))),
                     uHeightRange1 * WorldPerUv(gradU[1], gradV[1], vec2(textureSize(uTexNormal1, 0))));
            vec4 reliefOut = LayeredReliefGBuffer(normalMap0, normalMap1, layerDepths);
        @end
        @if(o_normal_map && !o_layered_normal)
            @{t = o_normal_tex}
            vec4 normalOut = NormalMapGBuffer(normalMap@{t}, vTexCoordAdj@{t}, uMaterialMirror@{t}, gradU[@{t}],
                                              gradV[@{t}]);
            vec4 reliefOut = ReliefGBuffer(normalMap@{t}, uGapLine@{t});
        @end
        @if(o_layered_specular)
            vec4 specularMap = LayeredSpecularMap(specularMap0, specularMap1, layerShares.y);
            vec3 glowColor = LayeredGlow(texVal0.rgb, texVal1.rgb, specularMap0, specularMap1, layerShares.y);
            vec3 materialAlbedo = layerShares.y > 0.5 ? texVal1.rgb : texVal0.rgb;
        @end
        @if(o_specular_map && !o_layered_specular)
            @{t = o_specular_tex}
            vec4 specularMap = specularMap@{t};
            vec3 glowColor = texVal@{t}.rgb;
            vec3 materialAlbedo = texVal@{t}.rgb;
        @end

        @if(o_alpha) 
            vec4 texel;
        @else 
            vec3 texel;
        @end

        @if(o_2cyc)
            @{f_range = 2}
        @else
            @{f_range = 1}
        @end

        @for(c in 0..f_range)
            @if(c == 1)
                @if(o_alpha)
                    @if(o_c[c][1][2] == SHADER_COMBINED)
                        texel.a = WRAP(texel.a, -1.01, 1.01);
                    @else
                        texel.a = WRAP(texel.a, -0.51, 1.51);
                    @end
                @end

                @if(o_c[c][0][2] == SHADER_COMBINED)
                    texel.rgb = WRAP(texel.rgb, -1.01, 1.01);
                @else
                    texel.rgb = WRAP(texel.rgb, -0.51, 1.51);
                @end
            @end

            @if(!o_color_alpha_same[c] && o_alpha)
                texel = vec4(@{
                append_formula(o_c[c], o_do_single[c][0],
                            o_do_multiply[c][0], o_do_mix[c][0], false, false, true, c == 0)
                }, @{append_formula(o_c[c], o_do_single[c][1],
                            o_do_multiply[c][1], o_do_mix[c][1], true, true, true, c == 0)
                });
            @else
                texel = @{append_formula(o_c[c], o_do_single[c][0],
                            o_do_multiply[c][0], o_do_mix[c][0], o_alpha, false,
                            o_alpha, c == 0)};
            @end
        @end

        texel = WRAP(texel, -0.51, 1.51);
        texel = clamp(texel, 0.0, 1.0);
        @if(o_specular_map)
            // Emissive parts of the texture glow in its own color, whatever light the game gives them
            texel.rgb = mix(texel.rgb, glowColor, SpecularMapEmission(specularMap));
        @end
        // TODO discard if alpha is 0?
        @if(o_fog)
            @if(o_alpha)
                texel = vec4(mix(texel.rgb, vFog.rgb, vFog.a), texel.a);
            @else
                texel = mix(texel, vFog.rgb, vFog.a);
            @end
        @end

        @if(o_texture_edge && o_alpha)
            if (texel.a > 0.19) texel.a = 1.0; else discard;
        @end

        @if(o_alpha && o_noise)
            texel.a *= floor(clamp(random(vec3(floor(gl_FragCoord.xy * noise_scale), float(frame_count))) + texel.a, 0.0, 1.0));
        @end

        @if(o_grayscale)
            float intensity = (texel.r + texel.g + texel.b) / 3.0;
            vec3 new_texel = vGrayscaleColor.rgb * intensity;
            texel.rgb = mix(texel.rgb, new_texel, vGrayscaleColor.a);
        @end

        @if(o_alpha)
            @if(o_alpha_threshold)
                if (texel.a < 8.0 / 256.0) discard;
            @end
            @if(o_invisible)
                texel.a = 0.0;
            @end
            @{vOutColor} = texel;
            @{vOutFrontDepth} = vec4(texel.a >= 0.5 ? 1.0 / gl_FragCoord.w : 65504.0);
        @else
            @{vOutColor} = vec4(texel, 1.0);
            @{vOutFrontDepth} = vec4(1.0 / gl_FragCoord.w);
        @end

        @if(srgb_mode)
            @{vOutColor} = fromLinear(@{vOutColor});
        @end

        @if(o_normal_map)
            @{vOutNormal} = normalOut;
            @{vOutRelief} = reliefOut;
        @else
            @{vOutNormal} = vec4(0.0);
            @{vOutRelief} = vec4(0.0);
        @end
        @if(o_specular_map)
            @{vOutMaterial} = SpecularMapGBuffer(specularMap, materialAlbedo);
        @else
            @{vOutMaterial} = vec4(0.0);
        @end
        @if(o_surface_normal)
            float normalLen2 = dot(vSurfaceNormal, vSurfaceNormal);
            @{vOutSurfaceNormal} = normalLen2 > 1e-4 ? vec4(vSurfaceNormal * inversesqrt(normalLen2) * 0.5 + 0.5, 1.0)
                                                     : vec4(0.0);
        @else
            @{vOutSurfaceNormal} = vec4(0.0);
        @end
        @if(o_motion)
            // Where the surface was last frame less where it is, in clip units across the view, as this frame's camera
            // sees both. Unknown behind the camera.
            @{vOutMotion} = vPrevPos.z > 1e-4 ? vec4(vPrevPos.xy / vPrevPos.z - vCurPos.xy / vCurPos.z, 0.0, 0.0)
                                              : vec4(0.0);
        @else
            @{vOutMotion} = vec4(0.0);
        @end

        @if(o_prim_depth)
            gl_FragDepth = prim_depth;
        @end
    }
@end