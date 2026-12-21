
uniform sampler2D u_downsampleTex;
uniform float u_weights[8];
varying vec2 v_uv[8];
void main() {
  lowp vec3 result_1;
  lowp vec4 tmpvar_2 = texture2D(u_downsampleTex, v_uv[0]);
  result_1 = ((u_weights[0] * tmpvar_2.xyz) * tmpvar_2.xyz);
  lowp vec4 t3 = texture2D(u_downsampleTex, v_uv[1]);
  result_1 = (result_1 + ((u_weights[1] * t3.xyz) * t3.xyz));
  lowp vec4 t4 = texture2D(u_downsampleTex, v_uv[2]);
  result_1 = (result_1 + ((u_weights[2] * t4.xyz) * t4.xyz));
  lowp vec4 t5 = texture2D(u_downsampleTex, v_uv[3]);
  result_1 = (result_1 + ((u_weights[3] * t5.xyz) * t5.xyz));
  lowp vec4 t6 = texture2D(u_downsampleTex, v_uv[4]);
  result_1 = (result_1 + ((u_weights[4] * t6.xyz) * t6.xyz));
  lowp vec4 t7 = texture2D(u_downsampleTex, v_uv[5]);
  result_1 = (result_1 + ((u_weights[5] * t7.xyz) * t7.xyz));
  lowp vec4 t8 = texture2D(u_downsampleTex, v_uv[6]);
  result_1 = (result_1 + ((u_weights[6] * t8.xyz) * t8.xyz));
  lowp vec4 t9 = texture2D(u_downsampleTex, v_uv[7]);
  result_1 = (result_1 + ((u_weights[7] * t9.xyz) * t9.xyz));
  lowp vec4 tmpvar_10;
  tmpvar_10.w = 1.0;
  tmpvar_10.xyz = sqrt(result_1);
  gl_FragColor = tmpvar_10;
}