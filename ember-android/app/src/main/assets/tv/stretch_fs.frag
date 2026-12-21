
uniform highp float u_scanlines;
uniform sampler2D u_sharpenTex;
/* u_doSmoothen = 1 时才做纵向两行混合；纵向偏移为 0 时传 0，走直通分支。 */
uniform float u_doSmoothen;
varying vec2 v_uv[2];

void main() {
  /* fceux 原文（stretch.frag）无条件把本行与偏移 -0.25 行做平方和再开方：
       tmpvar_3 = c0*c0 + c1*c1;
       out = sqrt(mix(0.5*tmpvar_3, max(tmpvar_3-1.0,0.0), scanlines_term));
     纵向偏移归零时 c0 与 c1 是同一个点，上式在实数上等于 c0，
     但三个 lowp 浮点（8 位定点）来回一折腾会丢掉低位，像素边缘出现色阶断层，
     表现为文字周围一圈不干净的杂色。这里直接短路成单次采样。
     u_doSmoothen=1（偏移非零）时仍走原式。
     精度全部用 highp —— 这个 pass 的输出就是最终画面，lowp 不值得。 */
  vec3 c0 = texture2D(u_sharpenTex, v_uv[0]).rgb;

  if (u_doSmoothen < 0.5) {
    /* 直通：不做任何行间运算。扫描线强度为 0 时完全等价于原式。 */
    vec3 col = c0;
    if (u_scanlines > 0.0) {
      col = mix(col * col, max(col * col - 1.0, 0.0),
                (u_scanlines * (1.0 - abs(sin(((753.9822 * v_uv[0].y) - 0.3926991))))));
      col = sqrt(max(col, 0.0));
    }
    gl_FragColor = vec4(col, 1.0);
    return;
  }

  /* 原式：本行与偏移行平方和 */
  vec3 c1 = texture2D(u_sharpenTex, v_uv[1]).rgb;
  vec3 sq = c0 * c0 + c1 * c1;
  vec3 col = sqrt(mix(0.5 * sq, max(sq - 1.0, 0.0),
    (u_scanlines * (1.0 - abs(sin(((753.9822 * v_uv[0].y) - 0.3926991)))))));
  gl_FragColor = vec4(col, 1.0);
}