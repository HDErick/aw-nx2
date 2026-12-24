#version 450
// The frame enlarged to its place in the window (MW2_FSR, sharpen.cpp):
// FidelityFX Super Resolution 1.0's EASU (edge adaptive spatial upsampling),
// FsrEasuF of https://github.com/GPUOpen-Effects/FidelityFX-FSR
// (ffx-fsr/ffx_fsr1.h), written out without its portability macros. Twelve
// taps of the frame around each window pixel, weighed by a Lanczos-like
// kernel that is turned along the edge there and drawn out along it. RCAS
// (sharpen.frag) follows, as published.
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

precision highp float;
precision highp int;

layout(push_constant) uniform Push
{
    vec4 place;    // the frame's left and top on the target, and one over its width and height there
    vec4 params;   // unused
} push;
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(location = 0) out vec4 colour;

// Luma times two, as the filter takes it.
vec4 Luma(vec4 r, vec4 g, vec4 b) { return b * 0.5 + (r * 0.5 + g); }

// One quarter of the direction and the length of the edge: the cross of
// lumas around one of the four nearest texels, by its bilinear weight.
//    a
//  b c d
//    e
void Edge(inout vec2 direction, inout float extent, float weight, float a, float b, float c, float d, float e)
{
    // The published reciprocal of nought is a large number, not infinity.
    const float kLeast = 1.0 / 32768.0;
    float across = d - b;
    float lengthAcross = clamp(abs(across) / max(max(abs(d - c), abs(c - b)), kLeast), 0.0, 1.0);
    float down = e - a;
    float lengthDown = clamp(abs(down) / max(max(abs(e - c), abs(c - a)), kLeast), 0.0, 1.0);
    direction += vec2(across, down) * weight;
    extent += (lengthAcross * lengthAcross + lengthDown * lengthDown) * weight;
}

void Tap(inout vec3 sum, inout float weights, vec2 offset, vec2 direction, vec2 extent, float lobe, float clip, vec3 c)
{
    vec2 v = vec2(dot(offset, direction), dot(offset, vec2(-direction.y, direction.x))) * extent;
    float d2 = min(dot(v, v), clip);
    // An approximation of Lanczos2 with no sine, root or division:
    // (25/16 * (2/5 * x^2 - 1)^2 - (25/16 - 1)) * (1/4 * x^2 - 1)^2
    float wB = 2.0 / 5.0 * d2 - 1.0;
    float wA = lobe * d2 - 1.0;
    wB = 25.0 / 16.0 * wB * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA * wA;
    sum += c * w;
    weights += w;
}

void main()
{
    vec2 size = vec2(textureSize(frame, 0));
    vec2 texel = 1.0 / size;
    // The nearest texel above and to the left ('f'), and how far past it.
    vec2 at = (gl_FragCoord.xy - push.place.xy) * push.place.zw * size - 0.5;
    vec2 base = floor(at);
    vec2 pp = at - base;

    //    b c
    //  e f g h
    //  i j k l
    //    n o
    // Four gathers, each its bottom left, bottom right, top right and top left.
    vec2 p0 = (base + vec2(1.0, -1.0)) * texel;
    vec2 p1 = (base + vec2(0.0, 1.0)) * texel;
    vec2 p2 = (base + vec2(2.0, 1.0)) * texel;
    vec2 p3 = (base + vec2(1.0, 3.0)) * texel;
    vec4 bczzR = textureGather(frame, p0, 0), bczzG = textureGather(frame, p0, 1), bczzB = textureGather(frame, p0, 2);
    vec4 ijfeR = textureGather(frame, p1, 0), ijfeG = textureGather(frame, p1, 1), ijfeB = textureGather(frame, p1, 2);
    vec4 klhgR = textureGather(frame, p2, 0), klhgG = textureGather(frame, p2, 1), klhgB = textureGather(frame, p2, 2);
    vec4 zzonR = textureGather(frame, p3, 0), zzonG = textureGather(frame, p3, 1), zzonB = textureGather(frame, p3, 2);
    vec4 bczzL = Luma(bczzR, bczzG, bczzB), ijfeL = Luma(ijfeR, ijfeG, ijfeB);
    vec4 klhgL = Luma(klhgR, klhgG, klhgB), zzonL = Luma(zzonR, zzonG, zzonB);
    float b = bczzL.x, c = bczzL.y, i = ijfeL.x, j = ijfeL.y, f = ijfeL.z, e = ijfeL.w;
    float k = klhgL.x, l = klhgL.y, h = klhgL.z, g = klhgL.w, o = zzonL.z, n = zzonL.w;

    vec2 direction = vec2(0.0);
    float extent = 0.0;
    Edge(direction, extent, (1.0 - pp.x) * (1.0 - pp.y), b, e, f, g, j);
    Edge(direction, extent, pp.x * (1.0 - pp.y), c, f, g, h, k);
    Edge(direction, extent, (1.0 - pp.x) * pp.y, f, i, j, k, n);
    Edge(direction, extent, pp.x * pp.y, g, j, k, l, o);

    // Made one long, or straight across where there is no edge.
    float squared = dot(direction, direction);
    direction = squared < 1.0 / 32768.0 ? vec2(1.0, 0.0) : direction * inversesqrt(squared);
    // From {0 to 2} to {0 to 1}, shaped with a square.
    extent = extent * 0.5;
    extent *= extent;
    // The kernel drawn out by up to the square root of two on a diagonal.
    float stretch = 1.0 / max(abs(direction.x), abs(direction.y));
    vec2 extent2 = vec2(1.0 + (stretch - 1.0) * extent, 1.0 - 0.5 * extent);
    // The window's negative lobe by the edge: from the wide one to the narrow.
    float lobe = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * extent;
    float clip = 1.0 / lobe;

    vec3 cB = vec3(bczzR.x, bczzG.x, bczzB.x), cC = vec3(bczzR.y, bczzG.y, bczzB.y);
    vec3 cI = vec3(ijfeR.x, ijfeG.x, ijfeB.x), cJ = vec3(ijfeR.y, ijfeG.y, ijfeB.y);
    vec3 cF = vec3(ijfeR.z, ijfeG.z, ijfeB.z), cE = vec3(ijfeR.w, ijfeG.w, ijfeB.w);
    vec3 cK = vec3(klhgR.x, klhgG.x, klhgB.x), cL = vec3(klhgR.y, klhgG.y, klhgB.y);
    vec3 cH = vec3(klhgR.z, klhgG.z, klhgB.z), cG = vec3(klhgR.w, klhgG.w, klhgB.w);
    vec3 cO = vec3(zzonR.z, zzonG.z, zzonB.z), cN = vec3(zzonR.w, zzonG.w, zzonB.w);

    vec3 sum = vec3(0.0);
    float weights = 0.0;
    Tap(sum, weights, vec2(0.0, -1.0) - pp, direction, extent2, lobe, clip, cB);
    Tap(sum, weights, vec2(1.0, -1.0) - pp, direction, extent2, lobe, clip, cC);
    Tap(sum, weights, vec2(-1.0, 1.0) - pp, direction, extent2, lobe, clip, cI);
    Tap(sum, weights, vec2(0.0, 1.0) - pp, direction, extent2, lobe, clip, cJ);
    Tap(sum, weights, vec2(0.0, 0.0) - pp, direction, extent2, lobe, clip, cF);
    Tap(sum, weights, vec2(-1.0, 0.0) - pp, direction, extent2, lobe, clip, cE);
    Tap(sum, weights, vec2(1.0, 1.0) - pp, direction, extent2, lobe, clip, cK);
    Tap(sum, weights, vec2(2.0, 1.0) - pp, direction, extent2, lobe, clip, cL);
    Tap(sum, weights, vec2(2.0, 0.0) - pp, direction, extent2, lobe, clip, cH);
    Tap(sum, weights, vec2(1.0, 0.0) - pp, direction, extent2, lobe, clip, cG);
    Tap(sum, weights, vec2(1.0, 2.0) - pp, direction, extent2, lobe, clip, cO);
    Tap(sum, weights, vec2(0.0, 2.0) - pp, direction, extent2, lobe, clip, cN);

    // Held inside the four nearest texels' range: no ringing.
    vec3 least = min(min(cF, cG), min(cJ, cK)), most = max(max(cF, cG), max(cJ, cK));
    colour = vec4(clamp(sum / weights, least, most), 1.0);
}
