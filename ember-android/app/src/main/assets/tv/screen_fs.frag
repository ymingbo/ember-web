
uniform float u_colorMode;
uniform highp vec3 u_lightDir;
uniform highp vec3 u_viewPos;
uniform highp vec4 u_material;
uniform highp vec3 u_fresnel;
uniform highp vec4 u_shadowPlane;
uniform sampler2D u_stretchTex;
uniform sampler2D u_noiseTex;
/* CRT 关机动画。
   u_crtPhase = 0 正常显示；>0 关机进行中（0..1）。
   u_crtCollapse 纵向压缩量：1 = 原高，0 = 压成一条线。
   u_crtWidth    横向压缩量：1 = 原宽，0 = 收成一点。
   u_crtGlow     收成一点后的余辉亮度（0..1）。
   三个阶段：画面压成一条横线 → 横线收成一个点 → 亮点渐灭。 */
uniform float u_crtPhase;
uniform float u_crtCollapse;
uniform float u_crtWidth;
uniform float u_crtGlow;
varying highp vec2 v_uv;
varying highp vec3 v_norm;
varying highp vec3 v_pos;
varying highp vec2 v_noiseUV;

/* 真实显像管关机时，偏转线圈电流消失，光栅先塌成水平亮线再收成中心点，
   亮度在这个过程中反而升高（能量集中），最后随余辉一同熄灭。
   这里把这个过程参数化：uv 先按 collapse/width 向中心挤压采样，
   再按压缩量提升亮度补偿（面积越小越亮）。 */

const vec3 phosphorWeights = vec3(0.299, 0.587, 0.114);
const vec3 phosphorGreen = vec3(0.2, 1.0, 0.25);
vec3 screenColor(vec3 rgb, float mode) {
  vec3 tint = mix(phosphorGreen, vec3(1.0), clamp(mode - 1.0, 0.0, 1.0));
  return mix(rgb, dot(rgb, phosphorWeights) * tint, clamp(mode, 0.0, 1.0));
}

void main() {
  lowp vec3 color_1;
  /* 采样坐标向中心挤压。0.5 是屏幕中心，乘缩放系数后画面就被压扁。 */
  highp vec2 crtUv = v_uv;
  if (u_crtPhase > 0.001) {
    crtUv = 0.5 + (v_uv - 0.5) / vec2(max(u_crtWidth, 0.0008), max(u_crtCollapse, 0.0008));
  }
  lowp vec4 tmpvar_2 = texture2D(u_stretchTex, crtUv);
  color_1 = (tmpvar_2.xyz * tmpvar_2.xyz);

  /* 挤压后的有效区域之外全黑：只保留缩放后区域内的采样，外面是屏幕玻璃本身。
     不做这一步，挤压系数让 uv 越界后 CLAMP_TO_EDGE 会把边缘像素拉成横条。
     羽化宽度必须是**相对**的：压缩到很小时区域本身只有几个像素宽，
     固定 0.004 的绝对羽化会把整片区域都吃掉（曾经因此画面直接消失）。 */
  if (u_crtPhase > 0.001) {
    highp vec2 lo = 0.5 - 0.5 * vec2(u_crtWidth, u_crtCollapse);
    highp vec2 hi = 0.5 + 0.5 * vec2(u_crtWidth, u_crtCollapse);
    highp float inside =
      step(lo.x, v_uv.x) * step(v_uv.x, hi.x) *
      step(lo.y, v_uv.y) * step(v_uv.y, hi.y);
    /* 羽化带取区域自身尺寸的 10%，上下限各卡一道，避免极小区域被吃穿。 */
    highp vec2 fw = max(vec2(u_crtWidth, u_crtCollapse) * 0.1, vec2(0.0008));
    highp vec2 dEdge = min(v_uv - lo, hi - v_uv) / fw;
    highp float feather = clamp(min(dEdge.x, dEdge.y), 0.0, 1.0);
    color_1 *= inside * feather;
    /* 亮度补偿：电子束压到极小面积时能量密度暴涨，真实显像管在这一瞬是过曝的。
       但增益必须**跟着压缩进度慢慢起**，不能一上来就给满 ——
       压缩刚开始（面积还有一大半）就抬亮度，会先把整屏打白，
       观感是「画面全白」而不是「画面塌缩」，塌缩过程就被白盖住了。

       用压缩进度（1-面积比例）的平方做权重：压缩到一半才开始明显提亮，
       收到线/点时全力过曝。上限 6 倍 —— 足够刺眼，又不至于整片糊成白块。 */
    highp float crtArea = u_crtCollapse * u_crtWidth;
    highp float squashProgress = clamp(1.0 - crtArea, 0.0, 1.0);
    highp float gainWeight = squashProgress * squashProgress;
    highp float areaGain = pow(1.0 / max(crtArea, 0.000001), 0.5);
    color_1 *= mix(1.0, min(areaGain, 6.0), gainWeight);
    /* 光栅往白里推：只**放大原有颜色**，绝不加常数项。
       之前写了 +0.35 的加法，暗部画面会被整体抬亮成灰白一片 —— 那就是白屏的来源。 */
    highp float overdrive = squashProgress * squashProgress * squashProgress;
    color_1 = mix(color_1, color_1 * 1.25, overdrive * 0.8);

    /* 收成一点后的中心光点。真实余辉不是一个柔和的高斯光斑，
       而是一个**炽白的硬核 + 一圈光晕**：核心几乎纯白过曝，外围才渐暗。 */
    highp vec2 fromCenter = (v_uv - 0.5) * vec2(1.0, 1.5);
    highp float d2 = dot(fromCenter, fromCenter);
    /* 硬核：很小的点，纯白过曝 */
    highp float core = exp(-d2 * 9000.0);
    /* 光晕：只贴核心一圈。系数必须够大，否则 exp 在屏幕边缘还有残余值，
       乘以 0.85 就成了整屏泛白 —— 那是白屏的第二个来源。 */
    highp float halo = exp(-d2 * 1400.0);
    highp vec3 spotCol = vec3(1.0, 0.98, 0.94) * (core * 1.8 + halo * 0.45);
    color_1 += spotCol * u_crtGlow;
  }
  highp vec3 tmpvar_3 = normalize(v_norm);
  /* 屏幕玻璃的高光「重影」采样 —— 关掉。
     原版把画面沿法线反方向偏移 0.021 个 uv 再取一次色，乘 0.018 叠上去，
     模拟显像管玻璃内表面的反射。在纯色区域看不出来，但文字边缘会被
     复制出一层错位的淡影，笔画看着发毛、不干净。
     代价：玻璃表面少了那点反光质感，文字变锐利。 */
  // lowp vec4 tmpvar_4 = texture2D(u_stretchTex, (v_uv - (0.021 * tmpvar_3.xy)));
  // color_1 = (color_1 + ((0.018 * tmpvar_4.xyz) * tmpvar_4.xyz));
  /* 画面边缘软化 —— 上游原版逻辑。

     vec2 tmpvar_5 = max((abs(v_uv - 0.5) - vec2(0.4814453, 0.484375)), 0.0);
     float tmpvar_6 = clamp((3.0 - (9000.0 * dot(tmpvar_5, tmpvar_5))), 0.0, 1.0);
     color_1 = (color_1 * tmpvar_6);

     逻辑：abs(v_uv-0.5) 在 0.4814453 以内 → tmpvar_5=0 → tmpvar_6=clamp(3,0,1)=1；
     越往外 tmpvar_5 线性增大，9000 倍平方迅速把 3 拉到 0 → 边缘平滑淡出。
     0.5-0.4814453 = 0.0185547，这就是软化的宽度（约 1.9% 画面宽）。
     同时光照项 (0.638*tmpvar_6 + 0.362) 也跟着从 1.0 落到 0.362，
     边缘既有亮度淡出又有高光衰减，所以看起来柔和而不是硬切。
     idx 纹理带左右 overscan（IDX_W=280），这段必须保留。 */
  highp vec2 tmpvar_5 = max((abs(v_uv - 0.5) - vec2(0.4814453, 0.484375)), 0.0);
  highp float tmpvar_6 = clamp((3.0 - (9000.0 * dot(tmpvar_5, tmpvar_5))), 0.0, 1.0);
  color_1 = (color_1 * tmpvar_6);
  highp float result_7;
  highp vec3 tmpvar_8 = normalize((u_lightDir + normalize((u_viewPos - v_pos))));
  highp float tmpvar_9 = dot(tmpvar_3, u_lightDir);
  if ((tmpvar_9 > 0.0)) {
    result_7 = (mix(u_material.x, (u_material.y * pow(max(dot(tmpvar_3, tmpvar_8), 0.0), u_material.z)),
      (u_fresnel.x + (u_fresnel.y * pow((1.0 - tmpvar_9), u_fresnel.z)))) * tmpvar_9);
  } else {
    result_7 = (-(tmpvar_9) * u_material.w);
  }
  /* 屏幕半圆阴影。
     原式是 clamp(38.0 * d, 0.0, 1.0)：斜率 38 表示在极短距离内就从 0 跳到 1，
     clamp 又把两端直接拍平，中间几乎没有过渡区 —— 结果是边界成了一条硬边，
     半圆弧线上插值一抖动就出现肉眼可见的色阶断层。
     改成 smoothstep：斜率仍然是 38（阴影落点位置不变），但用三次平滑曲线
     在 0..1 之间过渡，硬边变成柔和的光晕。系数 0.21/0.79 是原版明暗对比，保留。 */
  highp float shadowD = 38.0 * max((dot(u_shadowPlane.xyz, v_pos)
    - u_shadowPlane.w), (v_pos.z - 0.023));
  /* 阴影过渡带加极微量抖动，打散 8 位色深的色阶断层。
     屏幕暗部亮度只落在 22~54/255 这一小段，这个区间里 8 位色深只能分出十几档，
     再平滑的渐变也会被量化成一圈圈台阶。加约 1/255 的抖动把量化误差摊成细密网点。
     用 gl_FragCoord 做的屏幕空间哈希，不用数组（部分 GLSL 驱动对常量数组支持不好）；
     幅度压到 1/255 —— 只够打散色阶，在被照亮的画面区域看不出颗粒，
     那层逐像素随机噪声仍然保持关闭（见下方注释）。 */
  highp float shadowMix = clamp(smoothstep(0.0, 1.0, shadowD), 0.0, 1.0);
  result_7 = (result_7 * (0.21 + (0.79 * shadowMix)));
  lowp vec4 tmpvar_10;
  tmpvar_10.w = 1.0;
  /* 逐像素随机噪声 —— 关掉。
     原版给每个像素叠 ±0.0059（0.01171875 × (noise-0.5)）的随机扰动，
     模拟 CRT 的电子噪点。幅度在纯色背景上察觉不到，但经过 sqrt 曲线
     在文字边缘的过渡区被放大，形成肉眼可见的彩色杂点 ——
     这正是「文字周围有不干净像素」最直接的来源。
     代价：画面少了那层细微颗粒感，变成完全干净的数字画面。 */
  tmpvar_10.xyz = sqrt((color_1 + (result_7 * ((0.638 * tmpvar_6) + 0.362))));
  /* 输出端抖动（dithering）。
     屏幕暗部的亮度只落在 22~54/255 这一小段，8 位量化在这个区间只能分出十几档，
     阴影这种大面积平滑渐变就被切成一圈圈可见的色阶台阶。
     在写进帧缓冲之前给每个像素按屏幕坐标叠约 1/255 的伪随机偏移，
     把量化误差摊成细密网点，肉眼看到的就是连续过渡。
     幅度 1/255 是标准值：够打散色阶，但远低于可见颗粒的阈值，
     不会重新引入上面关掉的那层 CRT 噪点。 */
  highp float ditherN = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
  tmpvar_10.xyz = tmpvar_10.xyz + (ditherN - 0.5) / 255.0;
  tmpvar_10.xyz = screenColor(clamp(tmpvar_10.xyz, 0.0, 1.0), u_colorMode);
  gl_FragColor = tmpvar_10;
}
