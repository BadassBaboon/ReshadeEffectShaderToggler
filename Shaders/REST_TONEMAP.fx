#include "REST_Common.fxh"

//By Krzysztof Narkowicz (https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/)
float3 ACESFilm(float3 x)
{
    float a = 2.51f;
    float b = 0.03f;
    float c = 2.43f;
    float d = 0.59f;
    float e = 0.14f;
    return saturate((x*(a*x+b))/(x*(c*x+d)+e));
}

float3 ACESFilmInv(float3 x)
{
    float a = 2.51f;
    float b = 0.03f;
    float c = 2.43f;
    float d = 0.59f;
    float e = 0.14f;
    return -(sqrt(-(4.0*c*e-d*d)*x*x + 2.0*(2.0*a*e-b*d)*x + b*b) + d*x-b) / (2.0*(c*x-a));
}

float SanitizeFinite(float v)
{
#if __RENDERER__ == 0x9000
    // The D3D9 shader compiler folds isfinite to true.
    return abs(v) <= 3.402823466e+38f ? v : 0.0f;
#else
    return isfinite(v) ? v : 0.0f;
#endif
}

float3 SanitizeFiniteRGB(float3 v)
{
    return float3(SanitizeFinite(v.x), SanitizeFinite(v.y), SanitizeFinite(v.z));
}

void TonemapHDRtoSDR(in float4 pos : SV_Position, in float2 texcoord : Texcoord, out float4 o : SV_Target0)
{
    float4 color = tex2D(REST_BackBuffer, texcoord);
    // The curve reaches white below 8. Bound the input before the quadratic can overflow.
    color.rgb = ACESFilm(clamp(SanitizeFiniteRGB(color.rgb), 0.0f, 8.0f));
    o = color;
}

void TonemapSDRtoHDR(in float4 pos : SV_Position, in float2 texcoord : Texcoord, out float4 o : SV_Target0)
{
    float4 color = tex2D(REST_BackBuffer, texcoord);
    color.rgb = SanitizeFiniteRGB(ACESFilmInv(saturate(SanitizeFiniteRGB(color.rgb))));
    o = color;
}

technique REST_TONEMAP_TO_SDR
{
    pass
    {
        VertexShader = REST_FullscreenVS;
        PixelShader = TonemapHDRtoSDR; 
    }
}

technique REST_TONEMAP_TO_HDR
{
    pass
    {
        VertexShader = REST_FullscreenVS;
        PixelShader = TonemapSDRtoHDR; 
    }
}
