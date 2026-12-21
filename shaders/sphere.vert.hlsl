StructuredBuffer<float> pos_x  : register(t0, space0);
StructuredBuffer<float> pos_y  : register(t1, space0);
StructuredBuffer<float> pos_z  : register(t2, space0);
StructuredBuffer<float> radii  : register(t3, space0);

cbuffer CameraUniforms : register(b0, space1) {
  float4x4 view_proj;
  float3 camera_right;
  float _pad0;
  float3 camera_up;
  float _pad1;
};

struct VSOutput {
  float4 clip_pos : SV_Position;
  float2 uv       : TEXCOORD0;
  float3 color    : COLOR0;
};

static const float2 kQuadCorners[6] = {
  float2(-1.0, -1.0), float2( 1.0, -1.0), float2( 1.0,  1.0),
  float2(-1.0, -1.0), float2( 1.0,  1.0), float2(-1.0,  1.0)
};

VSOutput main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
  float3 center = float3(pos_x[iid], pos_y[iid], pos_z[iid]);
  float r = radii[iid];
  float2 corner = kQuadCorners[vid];

  float3 world_pos = center + (camera_right * corner.x + camera_up * corner.y) * r;

  VSOutput out_v;
  out_v.clip_pos = mul(view_proj, float4(world_pos, 1.0));
  out_v.uv = corner;

  // Color-code by radius (bullets = warm amber, enemies/player = cool cyan)
  out_v.color = (r < 0.25) ? float3(1.0, 0.55, 0.15) : float3(0.20, 0.78, 1.0);
  return out_v;
}
