
precision highp float;

varying vec3 v_normal;
varying vec3 v_color;
varying vec3 v_pos;

uniform vec3  u_lightDir;
uniform vec3  u_viewPos;
uniform float u_ledOn;
uniform vec3  u_ledColor;
uniform float u_panelTop;
uniform float u_panelBottom;
uniform vec4  u_material;
uniform vec3  u_fresnel;

/* =========================================================================
   控制面板：面板本体 + 按键 + 音量旋钮
   ---------------------------------------------------------------------
   拟物立体的核心原理（经典 skeuomorphic 控件的做法，与 CSS box-shadow
   inset 同源）：
     · 倒角不是「一圈边框」，是**四条边**：上边亮、下边暗、左右居中
     · 每条边有两层色：外层强（高光/阴影）+ 内层弱（过渡）
       只有一层像画了条线，两层才像被切削出来的立体件
     · 按下 = 把四条边的明暗**整体翻转**，不需要真的移动几何
   按键在屏幕上只有 40px 宽、倒角 2~3px，连续法线求导会得到一段模糊
   过渡；确定性四边明暗能落在该落的那一个像素上，锐度与采样密度无关。
   ========================================================================= */

/* 每个控件：(中心x, 中心y, 半宽, 半高) */
uniform vec4 u_ctlRect[6];
/* (圆角, 倒角宽, 是否圆形, 按下量 0~1) */
uniform vec4 u_ctlStyle[6];
uniform int  u_ctlCount;
uniform float u_knobAngle;

/* 圆角矩形距离场：外部为正、内部为负、边上为 0 */
float ctlDist(vec2 p, vec2 halfSize, float r) {
  vec2 q = abs(p) - halfSize + vec2(r);
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

/* -------------------------------------------------------------------------
   圆角矩形按键：四条边倒角
   p       相对中心坐标
   half    半宽半高
   r       圆角
   bev     倒角宽（网格单位）
   pressed 0 = 凸起，1 = 凹陷
   base    键帽颜色
   ------------------------------------------------------------------------- */
vec3 skeuoKey(vec2 p, vec2 hs, float r, float bev, float pressed, vec3 base) {
  float d = ctlDist(p, hs, r);

  /* e：倒角进度，0 = 最外沿（d=0），1 = 倒角内沿（d=-bev）已进入平面。
     d 在控件内部为负，所以必须是 e = -d/bev 才是「从外往里」的正向进度。
     （写成 1+d/bev 得到的是反向进度，会让强光落在控件内部、
       外沿反而只剩弱光 —— 屏幕上就是按钮外面一圈反常的亮框。） */
  float e = clamp(-d / max(bev, 1e-4), 0.0, 1.0);

  vec2 nq = p / max(hs, vec2(1e-4));

  /* 四条边的权重：只在最外圈 40% 起作用 */
  float wTop = 0.0, wBot = 0.0, wLft = 0.0, wRgt = 0.0;
  if (abs(nq.y) >= abs(nq.x)) {
    float k = clamp((abs(nq.y) - 0.60) / 0.40, 0.0, 1.0);
    if (nq.y > 0.0) wTop = k; else wBot = k;
  } else {
    float k = clamp((abs(nq.x) - 0.60) / 0.40, 0.0, 1.0);
    if (nq.x > 0.0) wRgt = k; else wLft = k;
  }

  /* 四条边的明暗方向。
     凸起（pressed=0）：上沿受光 → 亮；下沿背光 → 暗。
     凹陷（pressed=1）：反转 —— 上沿成阴影、下沿成受光亮边。 */
  float lit  = wTop - wBot;
  float side = wRgt - wLft;

  /* 两层色带，都用 e（0=最外沿 → 1=进平面）：
       外层：e 从 0 到 0.45 衰减，紧贴外沿的强高光 / 强阴影
       内层：e 在 0.12~0.85 之间，倒角中段的弱过渡
     外层强 + 内层弱是经典搭配，只有一层会像画了条边线。 */
  float outer = smoothstep(0.45, 0.0, e);
  float inner = smoothstep(0.12, 0.40, e) * smoothstep(0.85, 0.55, e);

  /* 上下轴幅度大（主光在上），左右轴幅度小 */
  float shade = lit * (outer * 1.00 + inner * 0.40)
              + side * (outer * 0.50 + inner * 0.22);

  /* 面内亮度：凹陷时略暗 */
  float face = mix(1.0, 0.88, pressed);

  /* ---- 凸起 / 凹陷两套明暗 ----
     凸起：外沿上亮下暗，边是凸出来的亮棱
     凹陷：外沿上暗下亮，边是陷下去的暗棱
     两者整体换一套符号，不走简单取反。 */
  float up = wTop - wBot;          /* >0 → 屏幕上边，<0 → 屏幕下边 */

  float edgeLit;
  float innerLit;
  if (pressed > 0.5) {
    /* 凹进去：上沿压暗（阴影挡住光），下沿提亮（凹壁迎光）→ 用 -up */
    edgeLit  = -up * outer * 5.80 + (wLft - wRgt) * outer * 1.60;
    innerLit = -up * inner * 2.60;
  } else {
    /* 凸出来：上沿提亮（迎光高光），下沿压暗 → 用 +up */
    edgeLit  = up * outer * 0.85 + (wRgt - wLft) * outer * 0.30;
    innerLit = up * inner * 0.30;
  }

  /* 凹陷时整体压暗一档：坑里的光被挡住 */
  float sink = mix(1.0, 0.52, pressed);

  float k = 1.0 + edgeLit + innerLit;

  vec3 col = base * face * sink * clamp(k, 0.04, 4.20);
  return col;
}


/* 控件覆盖度：内部严格 1、外部严格 0。
   只在 d ∈ [-aaWidth, 0] 这条窄带里抗锯齿，带外一律 0，
   控件外侧不参与混合，避免按键周围出现比面板亮的围框。 */
float ctlCoverage(float d, float aaWidth) {
  /* d<0 在内部。aaWidth 内线性过渡到 0，带外严格 0。 */
  return 1.0 - smoothstep(-aaWidth, 0.0, d);
}

/* ===================================================================
   键帽图标（SDF，全部在面板着色器里画，不额外传贴图）
   坐标 p 相对键帽中心，单位与网格一致。
   =================================================================== */

/* 电源符号：圆环 + 竖线，s 是图标尺度 */
float iconPower(vec2 p, float s) {
  vec2 n = p / max(s, 1e-5);
  /* n.y > 0 为屏幕上方 */
  float up = n.y;

  /* 圆环：圆心低于中心 0.18，留出上方竖线的空间 */
  float ring = abs(length(vec2(n.x, up + 0.18)) - 0.62) - 0.17;
  /* 圆环顶部开口 */
  ring = mix(ring, 1.0, smoothstep(0.30, 0.55, up));

  /* 竖线：从圆环内部向上穿出环顶 */
  float bar = max(abs(n.x) - 0.17, max(-0.22 - up, up - 0.70));
  return min(ring, bar);
}

void main() {
  vec3 N = normalize(v_normal);
  vec3 L = normalize(u_lightDir);
  vec3 V = normalize(u_viewPos - v_pos);
  vec3 H = normalize(L + V);

  float NdotL = dot(N, L);
  float NdotH = max(dot(N, H), 0.0);

  /* 面板材质：与机身同一套公式，菲涅尔取定值（不要边缘柔光） */
  float fr = u_fresnel.x;
  float shaded;
  if (NdotL > 0.0) {
    shaded = mix(u_material.x, u_material.y * pow(NdotH, u_material.z), fr) * NdotL;
  } else {
    shaded = -NdotL * u_material.w;
  }

  vec3 radiance = (v_color * v_color) * vec3(0.42, 0.42, 0.90);
  vec3 amb = v_color * 0.16 + vec3(0.012, 0.012, 0.013);
  vec3 col = radiance * shaded * 7.5 + amb;

  /* 纵向受光：上沿略亮。底部保留足够亮度，避免面板最下方压成黑边 */
  float faceT = clamp((v_pos.y - u_panelBottom) / (u_panelTop - u_panelBottom), 0.0, 1.0);
  col *= 0.85 + 0.15 * faceT;

  /* =====================================================================
     控件：按键 + 旋钮
     ===================================================================== */
  for (int i = 0; i < 6; i++) {
    if (i >= u_ctlCount) break;
    vec4 rc = u_ctlRect[i];
    vec4 st = u_ctlStyle[i];
    vec2 rel = v_pos.xy - rc.xy;

    if (st.z > 1.5 && st.z < 2.5) {   /* 仅 2 = 指示灯圆孔 */
      /* ---------- 指示灯：面板上的一个小圆孔 ----------
         不是圆柱。真机指示灯是面板开孔 + 里面一颗灯珠：
           · 孔缘有一圈极细的暗边（孔壁挡住光）
           · 孔内是灯珠，熄灭时暗哑、亮起时发光
         孔内基色用近黑，靠 u_ledOn 决定是否点亮。 */
      float R = min(rc.z, rc.w);
      float d = length(rel) - R;
      if (d < 0.0) {
        float rr = length(rel) / max(R, 1e-4);
        /* 孔壁：最外圈 12% 是暗边，往里是灯珠面 */
        float wall = smoothstep(0.88, 1.0, rr);
        vec3 holeCol = mix(vec3(0.030, 0.030, 0.032), vec3(0.008, 0.008, 0.009), wall);
        /* 孔缘内上侧受光，给一道极细的亮弧，孔才有「开」的感觉 */
        float upArc = max(0.0, -normalize(rel + vec2(1e-6)).y);
        holeCol += vec3(0.055, 0.055, 0.058) * upArc * smoothstep(0.72, 0.98, rr) * (1.0 - wall);

        /* 通电时灯珠发光：中心最亮、向孔壁衰减；再叠一圈柔和的晕。
           灯珠面只在孔壁以内，不影响孔缘暗边。 */
        if (u_ledOn > 0.5) {
          float core = 1.0 - smoothstep(0.0, 0.92, rr);
          float glowRing = 1.0 - smoothstep(0.0, 1.15, rr);
          holeCol = mix(holeCol, u_ledColor, core * 0.92);
          holeCol += u_ledColor * (core * 0.55 + glowRing * 0.30);
        }

        float a = ctlCoverage(d, R * 0.05);
        col = mix(col, holeCol, a);
      }
    } else if (st.z > 0.5 && st.z < 1.5) {   /* 仅 1 = 旋钮圆柱 */
      /* ---------- 圆形控件：音量旋钮（圆柱） ----------
         径向距离决定「侧壁 → 顶面」：
           侧壁带法线朝外，上半圈受光、下半圈背光
           顶面法线朝前，均匀受光
         指示槽是一条细沟，凹进去所以压暗。 */
      float R = min(rc.z, rc.w);
      /* 侧壁环带按半径比例给，让受光渐变覆盖整个圆盘 */
      float rim = st.y;
      float d = length(rel) - R;
      if (d < 0.0) {
        /* e: 0 = 最外沿，1 = 圆心，按半径归一化 */
        float e = clamp(-d / max(R, 1e-4), 0.0, 1.0);
        vec2 dir = length(rel) > 1e-6 ? normalize(rel) : vec2(0.0, 1.0);

        /* ---- 圆柱光照：顶面平、侧壁立 ----
           顶面（rr < 1-wallBand）：法线全部朝前，是一个**平面**，
             所以整块顶面受光均匀，只在圆心留一点车削反光。
           侧壁（最外 wallBand 那圈）：法线朝径向外，
             上半圈迎光最亮、下半圈背光最暗，圆柱才立起来。
           两段分开算，顶面不会出现球冠状的亮心。 */
        float rr = length(rel) / max(R, 1e-4);
        float wallBand = 0.30;                    /* 最外 30% 半径是侧壁，内圈 70% 是平面顶面 */
        float w = smoothstep(1.0 - wallBand, 1.0, rr);   /* 0=顶面, 1=最外沿 */

        /* 顶面法线朝前；侧壁法线朝径向外。按 w 混合。 */
        /* 侧壁法线朝径向外并略微向下（-y），体现圆柱的高度差 */
        vec3 kNormal = normalize(mix(vec3(0.0, 0.0, 1.0), vec3(dir, -0.35), w));

        /* 光源偏上：上边缘亮、下边缘暗。网格 +y 朝下，屏幕上方为 -y。 */
        vec3 kLight = normalize(vec3(-0.15, 0.90, 0.42));
        float kDiff = max(dot(kNormal, kLight), 0.0);

        /* 顶面：环境光为主，几乎均匀；侧壁：漫反射占主导，拉开上下差 */
        float ambient = mix(0.50, 0.16, w);
        float diffuse = mix(0.12, 1.85, w);
        vec3 kcol = vec3(0.22, 0.22, 0.23) * (ambient + diffuse * kDiff);

        /* 顶面的车削纹：极淡的一圈反光，说明这是车出来的平面 */
        kcol *= 1.0 + 0.05 * smoothstep(0.42, 0.0, rr);

        /* 顶面与侧壁的分界线：一道极细的亮棱，平面边缘才利落 */
        float edgeLine = smoothstep(1.0 - wallBand - 0.035, 1.0 - wallBand, rr)
                       * (1.0 - smoothstep(1.0 - wallBand, 1.0 - wallBand + 0.035, rr));
        kcol += vec3(0.045, 0.045, 0.047) * edgeLine;

        /* 旋转指示槽：凹沟，靠近刻度的一侧压暗 */
        /* 钟面角 θ 从 12 点顺时针，屏幕方向 = (sin θ, -cos θ) */
        vec2 kdir = vec2(sin(u_knobAngle), -cos(u_knobAngle));
        float proj = dot(rel, kdir);
        float perp = length(rel - kdir * proj);
        float span = step(R * 0.10, proj) * step(proj, R * 0.80);
        float slotW = R * 0.075;
        float slot = span * (1.0 - smoothstep(slotW * 0.35, slotW, perp));
        kcol *= 1.0 - slot * 0.72;

        /* 边缘抗锯齿 */
        float a = ctlCoverage(d, rim * 0.06);
        col = mix(col, kcol, a);
      }
    } else {
      /* ---------- 圆角矩形按键 ---------- */
      float d = ctlDist(rel, rc.zw, st.x);
      if (d < st.y * 0.10) {
        vec3 kcol = skeuoKey(rel, rc.zw, st.x, st.y, st.w, vec3(0.16, 0.16, 0.17));

        /* 键帽图标：st.z 3 及以上是带图标的矩形键 */
        if (st.z > 2.5) {

          /* 图标尺度取键帽短边的一半，保证整个图标落在键帽里 */
          float s = min(rc.z, rc.w) * 0.62;
          /* 按下时图标向右下偏移，幅度与键帽凹陷一致 */
          vec2 ir = rel + vec2(-0.0040 * st.w, 0.0028 * st.w);
          float dsdf = iconPower(ir, s);

          /* 线宽约 1.5px（网格 0.0035），比键帽小得多，看起来是刻线 */
          float px = 0.0035;
          float ink = 1.0 - smoothstep(-px, px, dsdf);
          if (ink > 0.001) {
            /* 刻痕本身是凹的：按下（st.w=1）时键帽整体变暗，刻痕跟着更深，
               同时刻痕的上沿补一道暗边、下沿补一道微亮边，凹陷方向与键帽一致。 */
            float depth = mix(0.35, 0.52, st.w);
            vec3 inkCol = kcol * depth;
            /* 刻痕边缘的方向性：上方（-y）压暗、下方（+y）微亮，
               dsdf 的梯度方向由 rel 符号给出，这里用位置的 y 分量近似。 */
            float dirY = clamp(rel.y / max(rc.w, 1e-4), -1.0, 1.0);
            inkCol *= 1.0 - 0.16 * max(-dirY, 0.0);
            inkCol += vec3(0.020, 0.020, 0.021) * max(dirY, 0.0);
            kcol = mix(kcol, inkCol, ink);
          }
        }

        /* 覆盖度：控件外侧严格 0，不再混出亮框 */
        float a = ctlCoverage(d, st.y * 0.06);
        col = mix(col, kcol, a);
      }
    }
  }

  gl_FragColor = vec4(col, 1.0);
}