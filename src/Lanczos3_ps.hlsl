// GameScaler DX9 x86 - Lanczos3 pixel shader, Shader Model 3.0.
// Separable 6x6 kernel (36 texture samples) with optional anti-ringing.
// The 12 1D weights are computed once per output pixel, then reused for all taps.

sampler2D SourceTexture : register(s0);
float4 SourceSize      : register(c0); // xy = source width/height
float4 AntiRinging     : register(c1); // x = anti-ringing strength 0..1

static const float PI = 3.14159265358979323846;

float Sinc(float x)
{
    if (abs(x) < 0.00001)
        return 1.0;
    float px = PI * x;
    return sin(px) / px;
}

float Lanczos3(float x)
{
    x = abs(x);
    if (x >= 3.0)
        return 0.0;
    return Sinc(x) * Sinc(x / 3.0);
}

float4 PSMain(float2 uv : TEXCOORD0) : COLOR0
{
    float2 sourcePosition = uv * SourceSize.xy - 0.5;
    float2 basePosition = floor(sourcePosition);
    float2 fraction = sourcePosition - basePosition;

    // Compute one-dimensional filter weights once, rather than evaluating sin()
    // again for every 2D tap.
    float wx0 = Lanczos3(fraction.x + 2.0);
    float wx1 = Lanczos3(fraction.x + 1.0);
    float wx2 = Lanczos3(fraction.x);
    float wx3 = Lanczos3(fraction.x - 1.0);
    float wx4 = Lanczos3(fraction.x - 2.0);
    float wx5 = Lanczos3(fraction.x - 3.0);
    float wy0 = Lanczos3(fraction.y + 2.0);
    float wy1 = Lanczos3(fraction.y + 1.0);
    float wy2 = Lanczos3(fraction.y);
    float wy3 = Lanczos3(fraction.y - 1.0);
    float wy4 = Lanczos3(fraction.y - 2.0);
    float wy5 = Lanczos3(fraction.y - 3.0);

    float invX = rcp(max(wx0 + wx1 + wx2 + wx3 + wx4 + wx5, 0.000001));
    float invY = rcp(max(wy0 + wy1 + wy2 + wy3 + wy4 + wy5, 0.000001));
    wx0 *= invX; wx1 *= invX; wx2 *= invX;
    wx3 *= invX; wx4 *= invX; wx5 *= invX;
    wy0 *= invY; wy1 *= invY; wy2 *= invY;
    wy3 *= invY; wy4 *= invY; wy5 *= invY;

    float4 color = 0.0;
    // Each tap samples a texel centre using point filtering. Clamp addressing
    // handles the kernel at the image edges.
    #define TAP(X, Y, WX, WY) color += tex2D(SourceTexture, (basePosition + float2(X, Y) + 0.5) / SourceSize.xy) * (WX) * (WY)
    TAP(-2, -2, wx0, wy0);
    TAP(-1, -2, wx1, wy0);
    TAP(0, -2, wx2, wy0);
    TAP(1, -2, wx3, wy0);
    TAP(2, -2, wx4, wy0);
    TAP(3, -2, wx5, wy0);
    TAP(-2, -1, wx0, wy1);
    TAP(-1, -1, wx1, wy1);
    TAP(0, -1, wx2, wy1);
    TAP(1, -1, wx3, wy1);
    TAP(2, -1, wx4, wy1);
    TAP(3, -1, wx5, wy1);
    TAP(-2, 0, wx0, wy2);
    TAP(-1, 0, wx1, wy2);
    TAP(0, 0, wx2, wy2);
    TAP(1, 0, wx3, wy2);
    TAP(2, 0, wx4, wy2);
    TAP(3, 0, wx5, wy2);
    TAP(-2, 1, wx0, wy3);
    TAP(-1, 1, wx1, wy3);
    TAP(0, 1, wx2, wy3);
    TAP(1, 1, wx3, wy3);
    TAP(2, 1, wx4, wy3);
    TAP(3, 1, wx5, wy3);
    TAP(-2, 2, wx0, wy4);
    TAP(-1, 2, wx1, wy4);
    TAP(0, 2, wx2, wy4);
    TAP(1, 2, wx3, wy4);
    TAP(2, 2, wx4, wy4);
    TAP(3, 2, wx5, wy4);
    TAP(-2, 3, wx0, wy5);
    TAP(-1, 3, wx1, wy5);
    TAP(0, 3, wx2, wy5);
    TAP(1, 3, wx3, wy5);
    TAP(2, 3, wx4, wy5);
    TAP(3, 3, wx5, wy5);
    #undef TAP

    // Anti-ringing: constrain the Lanczos result to the range of its nearest
    // horizontal/vertical neighbours, matching the uploaded Lanczos shader design.
    float2 texel = 1.0 / SourceSize.xy;
    float3 n0 = tex2D(SourceTexture, uv + float2(-texel.x, 0.0)).rgb;
    float3 n1 = tex2D(SourceTexture, uv + float2( texel.x, 0.0)).rgb;
    float3 n2 = tex2D(SourceTexture, uv + float2(0.0, -texel.y)).rgb;
    float3 n3 = tex2D(SourceTexture, uv + float2(0.0,  texel.y)).rgb;
    float3 minimumSample = min(min(n0, n1), min(n2, n3));
    float3 maximumSample = max(max(n0, n1), max(n2, n3));
    color.rgb = lerp(color.rgb, clamp(color.rgb, minimumSample, maximumSample), saturate(AntiRinging.x));
    color.a = 1.0;
    return color;
}
