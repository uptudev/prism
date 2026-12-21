struct FSInput {
  float4 clip_pos : SV_Position;
  float2 uv       : TEXCOORD0;
  float3 color    : COLOR0;
};

float4 main(FSInput in_f) : SV_Target0 {
  float r2 = dot(in_f.uv, in_f.uv);
  if (r2 > 1.0) discard;

  // Reconstruct unit sphere normal for crisp 3D shading
  float z = sqrt(1.0 - r2);
  float3 normal = float3(in_f.uv.x, in_f.uv.y, z);
  float3 light_dir = normalize(float3(0.4, 0.7, 0.6));
  float diff = max(dot(normal, light_dir), 0.15);

  return float4(in_f.color * diff, 1.0);
}
