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

float3 SanitizeFinite(float3 v)
{
    return float3(
        isfinite(v.x) ? v.x : 0.0f,
        isfinite(v.y) ? v.y : 0.0f,
        isfinite(v.z) ? v.z : 0.0f);
}

void TonemapHDRtoSDR(in float4 pos : SV_Position, in float2 texcoord : Texcoord, out float4 o : SV_Target0)
{
    float4 color = tex2D(REST_BackBuffer, texcoord);
    color.rgb = ACESFilm(max(SanitizeFinite(color.rgb), 0.0f));
    o = color;
}

void TonemapSDRtoHDR(in float4 pos : SV_Position, in float2 texcoord : Texcoord, out float4 o : SV_Target0)
{
    float4 color = tex2D(REST_BackBuffer, texcoord);
    color.rgb = SanitizeFinite(ACESFilmInv(saturate(SanitizeFinite(color.rgb))));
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
