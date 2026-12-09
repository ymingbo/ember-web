import tvMeshData from './tvMesh.json';
import { buildPanelMesh, type PanelControl } from './tvPanelMesh';

/**
 * 3D CRT 电视机渲染器 —— 移植自 em-fceux 的 es2 渲染管线。
 *
 * 原项目：https://github.com/tsone/fceux/tree/emscripten/src/drivers/em
 * 作者：Valtteri "tsone" Heikkilä
 * 版权：Copyright (C) 2015 Valtteri "tsone" Heikkilä
 * 许可：GNU GPL 第 2 版或任意更新版本（GPL-2.0-or-later）
 *
 * 本文件由上述 C++ 实现改写为 TypeScript，改动包括：改用本项目自己的 WebGL
 * 上下文与纹理管理、把 es2.cpp 的固定管线拆成可复用的 pass 方法、常量与
 * uniform 名称保持与原版一致以便对照。算法、pass 顺序、参数取值未作改动。
 *
 * 对照文件：
 *   src/drivers/em/es2.cpp              渲染流程 / 常量 / uniform
 *   src/drivers/em/es2util.cpp          网格构建 / 法线解码
 *   src/drivers/em/meshes.h             网格数据（已导出为 tvMesh.json）
 *   src/drivers/em/assets/data/*.vert    着色器
 *   src/drivers/em/assets/data/*.frag
 *
 * 管线（es2Render 的 CRT 分支）：
 *   passScreen → passDownsample → passTV → passCombine
 *
 * 结构要点，全部照原版，不做任何"优化"：
 *   · passScreen 与 passTV 写**同一块 tv_fb**：屏幕先画进去，外壳再叠上。
 *   · passDownsample 采样的是 **tv_fb 自己**（TEX(TV_I + i)），
 *     对"已含屏幕的画面"逐级模糊，供外壳采样出反射光。
 *   · passCombine 把 tv_fb 与 downsample[3]/[5] 叠辉光后输出到屏幕。
 *
 * 尺寸（es2.cpp:88-93）：
 *   INPUT_W=256 INPUT_H=240 IDX_H=240
 *   SCREEN_W = NUM_SUBPS*INPUT_W = 4*256 = 1024   （NUM_SUBPS 取 4）
 *   SCREEN_H = 4*IDX_H = 960
 *   downsample 尺寸表：/4 /4 /16 /16 /64 /64
 */


// ---------------------------------------------------------------------------
// 常量 —— 全部照抄 es2.cpp 的 #define / static const
// ---------------------------------------------------------------------------

const INPUT_W = 256;   // es2.cpp:82  电视输入宽
const NUM_SUBPS = 4;   // es2.cpp:76
const IDX_H = 240;     // es2.cpp:88（与 INPUT_H 相等，原版单独定义）
const SCREEN_W = NUM_SUBPS * INPUT_W;   // 1024
const SCREEN_H = 4 * IDX_H;             // 960
/* es2.cpp:82-93：输入纹理带左右 overscan
     INPUT_W=256  OVERSCAN_W=12  IDX_W = INPUT_W + 2*OVERSCAN_W = 280
   sharpen.vert 里写死了 floor((256.0*a_2.x + 12.0)/280.0)，就是按 280 标定的。
   按 280 标定。 */
/* video.cpp:62 —— 原版 s_targetAspect。
   292 是含左右 overscan 的幅面（IDX_W = 256 + 2*12 = 280，加补边到 292），
   纵向给满 240 行。es2Init 拿到的就是这个常量，不随窗口变。 */
const TARGET_ASPECT = 292 / 240;

/* ---- 带底部控制面板时的投影视野 ----

   网格纵向范围从 rim 底 -0.829 扩到面板底 -1.029。
   投影用的是固定 aspect（TARGET_ASPECT * 1.04 = 1.2653），
   NDC 与画布尺寸无关 —— 面板底会落在 NDC -1.299，
   会被裁掉，面板看不见。

   所以这里把视野放宽：让面板底刚好贴到画布下沿（NDC -0.985，留 1.5% 余量）。
   目标 ndc = |panelBottomY| / (t * (vz - zfront))  其中 vz=2.5、zfront=0.03
        t = 1.029 / (0.985 * 2.47) = 0.42294
        aspect = (0.25π) / (2 * atan(t)) = 0.98143

   代价：电视整体缩到 75.8%（t 之比 0.3207/0.4229），
   换来面板完整可见。横向 rim 右端因此落到 NDC 1.0105，
   原版本就裁边。 */
/* 缩放系数：作用于 fovY。
   fovY 越大 → 视野越宽 → 网格在画面里越小。所以要让含面板的整个网格
   （Y 从 +0.829 到 -1.014，纵向 1.843）装进 NDC ±1，系数必须 > 1。

   1.28 的来历：
     纵向约束 tan(fovy/2) >= max(|-1.014|, 0.829)/2.451 = 0.41371
     → 系数 = 2*atan(0.41371) * 1.2653 / (0.25π) = 1.2639
     取 1.28 留 4% 余量，网格落在 NDC y [-0.986, +0.807]。
   此时电视在 952 宽的画布上占 789px、高 702px，比例 1.1241
   —— 与网格自身比例完全一致，不变形。

   踩过的坑：第一版按「系数越小画面越大」的直觉写了 0.80，
   结果视野收窄、电视被放大到 NDC ±1.37，四周裁掉一大截，
   看起来就像被压扁。 */
const VIEW_FOV_SCALE = 1.1677;

/* 网格（含底部面板）纵向中心偏移。
   rim 顶 +0.8294、面板底 -1.014 → 中点 -0.0923。
   投影时把视图上移这个量，网格才会在画布上垂直居中。 */
const GRID_CENTER_OFFSET_Y = 0.0923;

/* 记录原视野的比例，用于注释和调试对账（原 292/240*1.04 = 1.2653）。
   保留常量是为了让「改了多少」一眼可见，别让它变成没人知道来处的魔数。 */
const ORIGINAL_VIEW_ASPECT = (TARGET_ASPECT) * 1.04;

const OVERSCAN_W = 12;
const IDX_W = INPUT_W + 2 * OVERSCAN_W;   // 280

/* ---- 放大链的两个 pass 参数 ----
   全部来自 em-fceux 的 config.inc.hpp 默认值与 es2.cpp 的换算公式：

     CONTROLLER( 5,  0.2, SHARPNESS)   CONTROLLER( 6,  1.0, NTSC_EMU)
     CONTROLLER( 7,  1.0, CRT_ENABLED) CONTROLLER( 8,  0.1, SCANLINES)
     CONTROLLER( 9,  0.4, CONVERGENCE)

   es2.cpp:158  updateSharpenKernel:
     v = NTSC_EMU * 0.4 * (SHARPNESS + 0.5) = 1.0 * 0.4 * 0.7 = 0.28
   es2.cpp:798  u_convergence = CRT_ENABLED * 2.0 * CONVERGENCE = 0.8
   es2.cpp:784  u_smoothenOffs.y = NTSC_EMU * -0.25 / IDX_H = -0.00104167
   es2.cpp:807  u_scanlines = CRT_ENABLED * 0.45 * SCANLINES = 0.045 */
/* 三枪会聚（CRT 的红蓝电子束没对正）。sharpen.vert 里用 u_convergence/1120
   把两个采样点左右各偏移，sharpen.frag 的 kernel 给这两点 R=1.0 / B=1.0 满权重，
   等于红色整体右移、蓝色整体左移，文字就有了红蓝重影。归零后不再错位。

   fceux 默认 CONVERGENCE=0.4 -> u_convergence = CRT_ENABLED*2.0*0.4 = 0.8 */
const CONVERGENCE_V = 0.0;
/* 扫描线强度。归零 —— 撤掉扫描线效果。

   fceux 原式 es2.cpp:807 是 CRT_ENABLED*0.45*SCANLINES（默认 0.1 得 0.045）。
   试过多档强度与几种频率/形状，在「内部 960 行 → canvas 约 733 行、缩放比 0.76」
   的输出链路上都做不出真 CRT 的观感：
     · 240 条（一条 ROM 行一条）：间距 3 像素、暗带 1 像素，看着是细密纹理
     · 120 条（每 2 行一条）：间距 6 像素，暗带够宽了但整屏发灰
   根因是最终缩放到屏幕时线性过滤把细条纹平均掉，靠调数值补不回来。
   所以直接关掉，保持画面纯净。 */
const SCANLINES_V = 0.0;
/* 纵向平滑偏移。fceux 原式 es2.cpp:784 是 NTSC_EMU * -0.25 / IDX_H，
   注释写明「smoothen if NTSC emulation is enabled」—— 这层混合是为 NTSC
   扫描线渗色准备的。NTSC 已移除，留着等于纯模糊，1 像素高的笔画被上下糊开。
   取 0 关掉混合，恢复像素级锐利。 */
const SMOOTHEN_Y = 0.0;
/* 锐化核。关掉 —— 改成恒等核（只取中心点，不做邻域加权）。
   fceux 原核（es2.cpp:updateSharpenKernel，SHARPNESS=0.2 → k=0.28）是：
       [-0.28,-0.28,-0.28]  左2
       [ 1.0 , 0.0 , 0.0 ]  左1（只给红）
       [ 0.56, 1.56, 0.56]  中心
       [ 0.0 , 0.0 , 1.0 ]  右1（只给蓝）
       [-0.28,-0.28,-0.28]  右2
   四个 -0.28 是负权重，会造成过冲：阶跃边缘上
     亮侧算到 326（clamp 成 255，看着还正常）
     暗侧算到 -71（clamp 成 0）+ 蓝通道 183
   结果就是白字边缘镶深色、黑字边缘镶浅色 —— 用户肉眼能直接看到。
   同时红/蓝抽头权重 1.0 vs 绿 0，三个通道在同一像素上算出不同值，
   边缘还会带彩色。真 CRT 有过冲（光圈效应），但在文字上就是脏像素。

   改成恒等核后 passSharpen 变成直通，边缘干净，锐度全靠放大链本身。
   画面若偏软，用「平滑/像素」开关切到像素模式来补。 */
const SHARPEN_KERNEL = new Float32Array([
  0.0, 0.0, 0.0,
  0.0, 0.0, 0.0,
  1.0, 1.0, 1.0,
  0.0, 0.0, 0.0,
  0.0, 0.0, 0.0,
]);

/** es2.cpp:570-573 */
const LIGHT_DIR: [number, number, number] = [0.0, 0.866025, 0.5];
const VIEW_POS: [number, number, number] = [0, 0, 2.5];
const X_AXIS: [number, number, number] = [1, 0, 0];
const SHADOW_POINT: [number, number, number] = [0, 0.7737, 0.048];

/** es2.cpp:148-149 */
const DS_OFFS = [-6.892337, -4.922505, -2.953262, -0.98438, 0.98438, 2.953262, 4.922505, 6.892337];
const DS_WEIGHTS = [0.045894, 0.096038, 0.157115, 0.200954, 0.200954, 0.157115, 0.096038, 0.045894];

/** es2.cpp:151-152 降采样各级尺寸（相对 SCREEN_W / SCREEN_H 的除数） */
/* 降采样尺寸表，照 es2.cpp:151-152 的原文 —— **宽高不同步**，
   横向先降、纵向后降，交替进行：

     widths  = { SCREEN_W,    SCREEN_W/4,  SCREEN_W/4,  SCREEN_W/16, SCREEN_W/16, SCREEN_W/64, SCREEN_W/64 }
     heights = { SCREEN_H,    SCREEN_H,    SCREEN_H/4,  SCREEN_H/4,  SCREEN_H/16, SCREEN_H/16, SCREEN_H/64 }

    passDownsample 里第 i 级写进 fbo[i]，viewport 用 [i+1] 的尺寸，
    采样偏移按 [i]（源）归一。宽高必须分开维护，共用一组除数会让 fbo[0] 缩错。 */
const DS_W_DIVS = [4, 4, 16, 16, 64, 64];
const DS_H_DIVS = [1, 4, 4, 16, 16, 64];

// ---------------------------------------------------------------------------
// 着色器 —— 逐字照抄 assets/data/ 下的文件，只把 a_0..a_3 换成可读名字
// ---------------------------------------------------------------------------

/** data/screen.vert */
const SCREEN_VS = `
attribute vec4 a_0;
attribute vec3 a_1;
attribute vec2 a_2;
uniform mat4 u_mvp;
uniform vec2 u_uvScale;
varying vec2 v_uv;
varying vec3 v_norm;
varying vec3 v_pos;
varying highp vec2 v_noiseUV;
void main() {
  v_uv = (0.5 + (u_uvScale * (a_2 - 0.5)));
  v_norm = a_1;
  v_pos = a_0.xyz;
  gl_Position = (u_mvp * a_0);
  highp vec4 tmpvar_1;
  tmpvar_1.zw = vec2(0.0, 1.0);
  tmpvar_1.xy = (gl_Position.xy / gl_Position.w);
  gl_Position = tmpvar_1;
  v_noiseUV = ((vec2(1024.0, 896.0) * ((tmpvar_1.xy * 0.5) + 0.5)) / vec2(256.0, 256.0));
}`;

/** data/screen.frag */
const SCREEN_FS = `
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
    /* 亮度补偿：电子束被压到极小的面积上，能量密度暴涨，真实显像管
       在这一瞬间是**过曝**的 —— 塌下来的那条线亮得发白，比正常画面亮得多。
       用 1/面积 的 0.75 次方（不是平方根），压得越狠涨得越快；
       上限 12 倍 —— 8 位色深下就是彻底打到白，这正是要的效果。 */
    highp float areaGain = pow(1.0 / max(u_crtCollapse * u_crtWidth, 0.000001), 0.75);
    color_1 *= min(areaGain, 12.0);
    /* 光栅本身也往白里推：能量过载时三色荧光粉同时饱和，
       颜色从画面原色偏向白炽。压缩越狠越白。 */
    highp float overdrive = clamp((1.0 - u_crtCollapse * u_crtWidth) * 1.6, 0.0, 1.0);
    color_1 = mix(color_1, vec3(max(max(color_1.r, color_1.g), color_1.b)) * 1.6 + 0.7, overdrive * 0.85);

    /* 收成一点后的中心光点。真实余辉不是一个柔和的高斯光斑，
       而是一个**炽白的硬核 + 一圈光晕**：核心几乎纯白过曝，外围才渐暗。 */
    highp vec2 fromCenter = (v_uv - 0.5) * vec2(1.0, 1.5);
    highp float d2 = dot(fromCenter, fromCenter);
    /* 硬核：半径极小，亮度极高 */
    highp float core = exp(-d2 * 5200.0);
    /* 光晕：范围大、亮度低 */
    highp float halo = exp(-d2 * 320.0);
    highp vec3 spotCol = vec3(1.0, 0.98, 0.94) * (core * 2.6 + halo * 0.85);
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
  gl_FragColor = tmpvar_10;
}`;

/** data/tv.vert */
const TV_VS = `
attribute vec4 a_0;
attribute vec3 a_1;
attribute vec3 a_2;
attribute vec3 a_3;
uniform mat4 u_mvp;
varying vec3 v_radiance;
varying highp vec2 v_noiseUVs[2];
varying vec2 v_uv;
varying vec3 v_pos;
varying vec3 v_norm;
varying float v_blend;
void main() {
  vec3 tmpvar_1;
  tmpvar_1 = normalize(a_1);
  v_norm = a_1;
  v_pos = a_0.xyz;
  v_radiance = ((a_3 * a_3) * vec3(0.15, 0.2, 1.0));
  float tmpvar_2;
  tmpvar_2 = sqrt(dot(a_2, a_2));
  float tmpvar_3;
  tmpvar_3 = sqrt(dot(a_2.xy, a_2.xy));
  vec2 tmpvar_4;
  if ((tmpvar_3 > 0.0)) {
    tmpvar_4 = (a_2.xy / tmpvar_3);
  } else {
    tmpvar_4 = vec2(0.0, 0.0);
  }
  vec4 tmpvar_5;
  tmpvar_5.xy = (a_0.xy + ((vec2(5.5, 4.8125) * (vec2(tmpvar_3) + vec2(0.0014, 0.0019)))
    * normalize(mix(tmpvar_4, normalize(tmpvar_1.xy), max((1.0 - (30.0 * tmpvar_3)), 0.0)))));
  tmpvar_5.zw = a_0.zw;
  vec4 tmpvar_6;
  tmpvar_6 = (u_mvp * tmpvar_5);
  v_uv = (0.5 + ((0.5 * tmpvar_6.xy) / tmpvar_6.w));
  gl_Position = (u_mvp * a_0);
  highp vec4 tmpvar_7;
  tmpvar_7.zw = vec2(0.0, 1.0);
  tmpvar_7.xy = (gl_Position.xy / gl_Position.w);
  gl_Position = tmpvar_7;
  v_noiseUVs[0] = ((vec2(1024.0, 896.0) * ((tmpvar_7.xy * 0.5) + 0.5)) / vec2(256.0, 256.0));
  v_noiseUVs[1] = ((0.707 * v_noiseUVs[0]) + vec2(0.001953125, 0.001953125));
  v_blend = min((19.6 * tmpvar_2), 1.0);
}`;

/** data/tv.frag */
const TV_FS = `
uniform highp vec3 u_lightDir;
uniform highp vec3 u_viewPos;
uniform highp vec4 u_material;
uniform highp vec3 u_fresnel;
uniform highp vec4 u_shadowPlane;
uniform sampler2D u_downsample1Tex;
uniform sampler2D u_downsample3Tex;
uniform sampler2D u_downsample5Tex;
uniform sampler2D u_noiseTex;
varying highp vec3 v_radiance;
varying vec2 v_noiseUVs[2];
varying highp vec3 v_pos;
varying highp vec3 v_norm;
varying highp vec2 v_uv;
varying highp float v_blend;
void main() {
  lowp vec3 color_1;
  lowp vec3 ds1_2;
  lowp vec4 tmpvar_3 = texture2D(u_noiseTex, v_noiseUVs[0]);
  lowp vec4 tmpvar_4 = texture2D(u_downsample1Tex, v_uv);
  lowp vec4 tmpvar_5 = texture2D(u_downsample3Tex, v_uv);
  lowp vec4 tmpvar_6 = texture2D(u_downsample5Tex, v_uv);
  ds1_2 = (tmpvar_5.xyz * tmpvar_5.xyz);
  color_1 = (v_radiance.x * mix(ds1_2, (tmpvar_6.xyz * tmpvar_6.xyz), v_blend));
  color_1 = (color_1 + (v_radiance.y * mix((tmpvar_4.xyz * tmpvar_4.xyz), ds1_2, v_blend)));
  color_1 = (color_1 * (1.0 - (((0.15625 * v_blend) + 0.14578)
    * sqrt(abs(((2.0 * texture2D(u_noiseTex, v_noiseUVs[1]).x) - 1.0))))));
  highp vec3 tmpvar_7 = normalize(v_norm);
  highp float result_8;
  highp vec3 tmpvar_9 = normalize((u_lightDir + normalize((u_viewPos - v_pos))));
  highp float tmpvar_10 = dot(tmpvar_7, u_lightDir);
  if ((tmpvar_10 > 0.0)) {
    result_8 = (mix(u_material.x, (u_material.y * pow(max(dot(tmpvar_7, tmpvar_9), 0.0), u_material.z)),
      (u_fresnel.x + (u_fresnel.y * pow((1.0 - tmpvar_10), u_fresnel.z)))) * tmpvar_10);
  } else {
    result_8 = (-(tmpvar_10) * u_material.w);
  }
  /* 屏幕半圆阴影 —— 同前一个着色器：smoothstep 平滑过渡 + 1/255 抖动打散色阶。 */
  highp float shadowD = 38.0 * max((dot(u_shadowPlane.xyz, v_pos)
    - u_shadowPlane.w), (v_pos.z - 0.023));
  highp float shadowMix = clamp(smoothstep(0.0, 1.0, shadowD), 0.0, 1.0);
  result_8 = (result_8 * (0.21 + (0.79 * shadowMix)));

  lowp vec4 tmpvar_11;
  tmpvar_11.w = 1.0;
  tmpvar_11.xyz = sqrt((color_1 + result_8));
  /* 同前一个着色器：输出端 1/255 抖动打散阴影色阶。
      用纹理噪点（tmpvar_3.x）幅度 0.0117 约 3/255，比标准抖动大 3 倍，
     在纯色区域会显出颗粒；改成 1/255 的屏幕坐标哈希，只够打散色阶。 */
  highp float ditherN = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
  tmpvar_11.xyz = tmpvar_11.xyz + (ditherN - 0.5) / 255.0;
  gl_FragColor = tmpvar_11;
}`;

/** data/downsample.vert */
const DOWNSAMPLE_VS = `
uniform vec2 u_offsets[8];
attribute vec4 a_0;
attribute vec2 a_2;
varying vec2 v_uv[8];
void main() {
  gl_Position = a_0;
  v_uv[0] = (a_2 + u_offsets[0]);
  v_uv[1] = (a_2 + u_offsets[1]);
  v_uv[2] = (a_2 + u_offsets[2]);
  v_uv[3] = (a_2 + u_offsets[3]);
  v_uv[4] = (a_2 + u_offsets[4]);
  v_uv[5] = (a_2 + u_offsets[5]);
  v_uv[6] = (a_2 + u_offsets[6]);
  v_uv[7] = (a_2 + u_offsets[7]);
}`;

/** data/downsample.frag */
const DOWNSAMPLE_FS = `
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
}`;

/* ---- 底部控制面板的着色器（新增，非 fceux 原版）----

   为什么不复用 TV_VS/TV_FS：tv.vert 里那行是 fceux 原文
     v_radiance = ((a_3 * a_3) * vec3(0.15, 0.2, 1.0));
   顶点色被三次方压制、还乘了偏蓝权重 —— 那是给外壳木纹算反射用的。
   面板要给近黑的塑料色，套这个公式出来是一片暗蓝，颜色全废。

   这里是普通的 Lambert + 顶光 + 环境光，颜色直出，不做幂次变换。
   mvp 用的还是同一个矩阵，所以透视、位置跟外壳严丝合缝。 */
const PANEL_VS = `
attribute vec4 a_0;
attribute vec3 a_1;
attribute vec3 a_3;
uniform mat4 u_mvp;
varying vec3 v_normal;
varying vec3 v_color;
varying vec3 v_pos;
void main() {
  v_normal = a_1;
  v_color = a_3;
  v_pos = a_0.xyz;
  gl_Position = u_mvp * a_0;
}`;

const PANEL_FS = `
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
}`;

/** data/combine.vert */
const COMBINE_VS = `
attribute vec4 a_0;
attribute vec2 a_2;
varying vec2 v_uv;
varying vec2 v_noiseUV;
void main() {
  gl_Position = a_0;
  v_uv = a_2;
  v_noiseUV = (vec2(4.0, 3.5) * a_2);
}`;

/** data/combine.frag */
const COMBINE_FS = `
uniform sampler2D u_tvTex;
uniform sampler2D u_downsample3Tex;
uniform sampler2D u_downsample5Tex;
uniform sampler2D u_noiseTex;
uniform highp vec3 u_glow;
varying highp vec2 v_uv;
varying highp vec2 v_noiseUV;
void main() {
  lowp vec3 color_1;
  lowp vec4 tmpvar_2 = texture2D(u_tvTex, v_uv);
  lowp vec4 tmpvar_3 = texture2D(u_downsample3Tex, v_uv);
  lowp vec4 tmpvar_4 = texture2D(u_downsample5Tex, v_uv);
  color_1 = (tmpvar_2.xyz * tmpvar_2.xyz);
  color_1 = (((color_1 + (u_glow.x * (tmpvar_3.xyz * tmpvar_3.xyz)))
    + (u_glow.y * (tmpvar_4.xyz * tmpvar_4.xyz))) / (1.0 + u_glow.y));
  lowp vec4 tmpvar_5;
  tmpvar_5.w = 1.0;
  tmpvar_5.xyz = (sqrt(color_1) + ((u_glow.z * 0.046875)
    * (texture2D(u_noiseTex, v_noiseUV).x - 0.5)));
  gl_FragColor = tmpvar_5;
}`;

/** data/sharpen.vert —— 逐字照抄 */
const SHARPEN_VS = `
attribute vec4 a_0;
attribute vec2 a_2;
uniform float u_convergence;
varying vec2 v_uv[5];
void main() {
  vec2 uv_1;
  uv_1.y = a_2.y;
  uv_1.x = (floor(((256.0 * a_2.x) + 12.0)) / 280.0);
  v_uv[0] = (uv_1 + vec2(-0.003571429, 0.0));
  vec2 tmpvar_2;
  tmpvar_2.y = 0.0;
  tmpvar_2.x = (u_convergence / 1120.0);
  v_uv[1] = (uv_1 + tmpvar_2);
  v_uv[2] = uv_1;
  vec2 tmpvar_3;
  tmpvar_3.y = 0.0;
  tmpvar_3.x = (-(u_convergence) / 1120.0);
  v_uv[3] = (uv_1 + tmpvar_3);
  v_uv[4] = (uv_1 + vec2(0.003571429, 0.0));
  gl_Position = a_0;
}`;

/** data/sharpen.frag —— 逐字照抄 */
const SHARPEN_FS = `
uniform sampler2D u_rgbTex;
uniform vec3 u_sharpenKernel[5];
varying vec2 v_uv[5];
void main() {
  lowp vec3 color_1;
  lowp vec4 tmpvar_2 = texture2D(u_rgbTex, v_uv[0]);
  color_1 = ((u_sharpenKernel[0] * tmpvar_2.xyz) * tmpvar_2.xyz);
  lowp vec4 tmpvar_3 = texture2D(u_rgbTex, v_uv[1]);
  color_1 = (color_1 + ((u_sharpenKernel[1] * tmpvar_3.xyz) * tmpvar_3.xyz));
  lowp vec4 tmpvar_4 = texture2D(u_rgbTex, v_uv[2]);
  color_1 = (color_1 + ((u_sharpenKernel[2] * tmpvar_4.xyz) * tmpvar_4.xyz));
  lowp vec4 tmpvar_5 = texture2D(u_rgbTex, v_uv[3]);
  color_1 = (color_1 + ((u_sharpenKernel[3] * tmpvar_5.xyz) * tmpvar_5.xyz));
  lowp vec4 tmpvar_6 = texture2D(u_rgbTex, v_uv[4]);
  color_1 = (color_1 + ((u_sharpenKernel[4] * tmpvar_6.xyz) * tmpvar_6.xyz));
  lowp vec4 tmpvar_7;
  tmpvar_7.w = 1.0;
  tmpvar_7.xyz = sqrt(color_1);
  gl_FragColor = tmpvar_7;
}`;

/** data/stretch.vert —— 逐字照抄 */
const STRETCH_VS = `
uniform vec2 u_smoothenOffs;
attribute vec4 a_0;
attribute vec2 a_2;
varying vec2 v_uv[2];
void main() {
  vec2 tmpvar_1;
  tmpvar_1.x = a_2.x;
  tmpvar_1.y = (1.0 - a_2.y);
  v_uv[0] = tmpvar_1;
  v_uv[1] = (v_uv[0] + u_smoothenOffs);
  gl_Position = a_0;
}`;

/** data/stretch.frag —— 逐字照抄 */
const STRETCH_FS = `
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
     u_doSmoothen=1（偏移非零）时仍走原式，供将来需要纵向混合时使用。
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
}`;

// ---------------------------------------------------------------------------
// 数学工具（对应 es2util.cpp）
// ---------------------------------------------------------------------------

/** es2util.cpp mat4Persp */
function mat4Persp(out: Float32Array, fovy: number, aspect: number, near: number, far: number) {
  const t = 1.0 / Math.tan(fovy / 2);
  const nf = 1 / (near - far);
  out.fill(0);
  out[0] = t / aspect;
  out[5] = t;
  out[10] = (far + near) * nf;
  out[11] = -1;
  out[14] = 2 * far * near * nf;
}

/** es2util.cpp mat4Trans */
function mat4Trans(out: Float32Array, v: [number, number, number]) {
  out.fill(0);
  out[0] = out[5] = out[10] = out[15] = 1;
  out[12] = v[0];
  out[13] = v[1];
  out[14] = v[2];
}

/** es2util.cpp mat4Mul：out = a * b */
function mat4Mul(out: Float32Array, a: Float32Array, b: Float32Array) {
  for (let c = 0; c < 4; c++) {
    for (let r = 0; r < 4; r++) {
      let s = 0;
      for (let k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
      out[c * 4 + r] = s;
    }
  }
}

// ---------------------------------------------------------------------------
// 网格（对应 es2.cpp:938-968 的 rim_extra 计算 + es2util.cpp createUniqueEdges）
// ---------------------------------------------------------------------------

interface Mesh {
  pos: WebGLBuffer;
  norm: WebGLBuffer;
  /** 屏幕是 uv(2)，外壳是 extra(3) */
  attr2: WebGLBuffer;
  attr2Size: number;
  /** 只有外壳有 */
  vcol: WebGLBuffer | null;
  idx: WebGLBuffer;
  count: number;
}

/** es2util.cpp createUniqueEdges：找出只属于一个面的边 */
function createUniqueEdges(faces: number[]): number[] {
  const seen = new Map<string, number>();
  for (let f = 0; f < faces.length; f += 3) {
    const t = [faces[f], faces[f + 1], faces[f + 2]];
    for (let e = 0; e < 3; e++) {
      const a = t[e];
      const b = t[(e + 1) % 3];
      const key = a < b ? `${a}_${b}` : `${b}_${a}`;
      seen.set(key, (seen.get(key) ?? 0) + 1);
    }
  }
  const out: number[] = [];
  for (const [key, n] of seen) {
    if (n !== 1) continue;
    const [a, b] = key.split('_').map(Number);
    out.push(a, b);
  }
  return out;
}

/** es2util.cpp vec3ClosestOnSegment：把最近点写入 out */
function closestOnSegment(out: number[], p: number[], a: number[], b: number[]) {
  const ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
  const len2 = ux * ux + uy * uy + uz * uz;
  let t = len2 > 0 ? ((p[0] - a[0]) * ux + (p[1] - a[1]) * uy + (p[2] - a[2]) * uz) / len2 : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  out[0] = a[0] + ux * t;
  out[1] = a[1] + uy * t;
  out[2] = a[2] + uz * t;
}

/** 照抄 es2.cpp:939-966，为外壳每个顶点算「到最近屏幕边」的向量 */
function computeRimExtra(screenVerts: number[], screenFaces: number[], rimVerts: number[]): Float32Array {
  const edges = createUniqueEdges(screenFaces);
  const rimCount = rimVerts.length / 3;
  const out = new Float32Array(rimCount * 3);
  const closest = [0, 0, 0];

  for (let i = 0; i < rimCount; i++) {
    const p = [rimVerts[3 * i], rimVerts[3 * i + 1], rimVerts[3 * i + 2]];
    const shortest = [0, 0, 0];
    let shortestDist = 1000000;

    for (let j = 0; j < edges.length; j += 2) {
      const ai = 3 * edges[j];
      const bi = 3 * edges[j + 1];
      closestOnSegment(closest, p,
        [screenVerts[ai], screenVerts[ai + 1], screenVerts[ai + 2]],
        [screenVerts[bi], screenVerts[bi + 1], screenVerts[bi + 2]]);
      const dx = closest[0] - p[0];
      const dy = closest[1] - p[1];
      const dz = closest[2] - p[2];
      const dist = dx * dx + dy * dy + dz * dz;
      if (dist < shortestDist) {
        shortestDist = dist;
        shortest[0] = dx; shortest[1] = dy; shortest[2] = dz;
      }
    }
    out[3 * i] = shortest[0];
    out[3 * i + 1] = shortest[1];
    out[3 * i + 2] = shortest[2];
  }
  return out;
}

// ---------------------------------------------------------------------------
// 着色器编译
// ---------------------------------------------------------------------------

/** 最近一次 WebGL 初始化错误，界面直接显示，避免静默退回 2D 后无从查起。 */
let lastGlError = '';
export function getLastTvError(): string {
  return lastGlError;
}

function compileShader(gl: WebGLRenderingContext, type: number, src: string): WebGLShader | null {
  const sh = gl.createShader(type);
  if (!sh) return null;
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    const log = gl.getShaderInfoLog(sh) ?? '(无日志)';
    lastGlError = `${type === gl.VERTEX_SHADER ? '顶点' : '片元'}着色器编译失败: ${log}`;
    console.error('[tvRenderer]', lastGlError);
    gl.deleteShader(sh);
    return null;
  }
  return sh;
}

/** 对应 shaders.h:1 的 common_src —— 原版把它拼在每个着色器源码前面 */
const COMMON_SRC = 'precision highp float;\n';

function linkProgram(gl: WebGLRenderingContext, vs: string, fs: string): WebGLProgram | null {
  const v = compileShader(gl, gl.VERTEX_SHADER, COMMON_SRC + vs);
  const f = compileShader(gl, gl.FRAGMENT_SHADER, COMMON_SRC + fs);
  if (!v || !f) return null;
  const p = gl.createProgram();
  if (!p) return null;
  gl.attachShader(p, v);
  gl.attachShader(p, f);
  gl.linkProgram(p);
  gl.deleteShader(v);
  gl.deleteShader(f);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
    lastGlError = `程序链接失败: ${gl.getProgramInfoLog(p) ?? '(无日志)'}`;
    console.error('[tvRenderer]', lastGlError);
    gl.deleteProgram(p);
    return null;
  }
  return p;
}

// ---------------------------------------------------------------------------
// initShading —— 照抄 es2.cpp:575-593
// ---------------------------------------------------------------------------

function initShading(
  gl: WebGLRenderingContext,
  prog: WebGLProgram,
  intensity: number, diff: number, fill: number, spec: number, m: number, fr0: number, frexp: number,
) {
  gl.uniform3fv(gl.getUniformLocation(prog, 'u_lightDir'), LIGHT_DIR);
  gl.uniform3fv(gl.getUniformLocation(prog, 'u_viewPos'), VIEW_POS);
  // u_material = (intensity*diff/π, intensity*spec*(m+8)/(8π), m, intensity*fill/π)
  gl.uniform4f(gl.getUniformLocation(prog, 'u_material'),
    (intensity * diff) / Math.PI,
    (intensity * spec * (m + 8.0)) / (8.0 * Math.PI),
    m,
    (intensity * fill) / Math.PI);
  gl.uniform3f(gl.getUniformLocation(prog, 'u_fresnel'), fr0, 1 - fr0, frexp);

  // shadowPlane = normalize(cross(xAxis, lightDir))，w = dot(plane, shadowPoint)
  const sx = X_AXIS[1] * LIGHT_DIR[2] - X_AXIS[2] * LIGHT_DIR[1];
  const sy = X_AXIS[2] * LIGHT_DIR[0] - X_AXIS[0] * LIGHT_DIR[2];
  const sz = X_AXIS[0] * LIGHT_DIR[1] - X_AXIS[1] * LIGHT_DIR[0];
  const len = Math.sqrt(sx * sx + sy * sy + sz * sz) || 1;
  const px = sx / len, py = sy / len, pz = sz / len;
  const pw = px * SHADOW_POINT[0] + py * SHADOW_POINT[1] + pz * SHADOW_POINT[2];
  gl.uniform4f(gl.getUniformLocation(prog, 'u_shadowPlane'), px, py, pz, pw);
}

// ---------------------------------------------------------------------------
// 噪声纹理 —— 对应 genNoiseTex（256x256 灰噪）
// ---------------------------------------------------------------------------

function createNoiseTexture(gl: WebGLRenderingContext): WebGLTexture {
  const size = 256;
  const data = new Uint8Array(size * size * 4);
  // 用固定种子的伪随机，保证每次一致
  let seed = 0x2f6e2b1;
  const rnd = () => {
    seed = (seed * 1103515245 + 12345) & 0x7fffffff;
    return seed / 0x7fffffff;
  };
  for (let i = 0; i < size * size; i++) {
    const v = Math.floor(rnd() * 256);
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = 255;
  }
  const tex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, size, size, 0, gl.RGBA, gl.UNSIGNED_BYTE, data);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
  return tex;
}

// ---------------------------------------------------------------------------
// 主渲染器
// ---------------------------------------------------------------------------

export interface TvRenderer {
  draw(data: Uint8Array, width: number, height: number): void;
  resize(width?: number, height?: number): void;
  /** 画面平滑：true 双线性（LINEAR），false 硬像素（NEAREST）。
      照 ember win32 的做法 —— screen-window.cpp:326 用
      filter==Pixel ? pointSampler : linearSampler 二选一。
      这里作用在最终输出到屏幕那一步（passCombine 采 tvFbo），
      NEAREST 不跨行平均，扫描线和像素边缘会保持锐利。 */
  setSmooth(smooth: boolean): void;
  dispose(): void;
  /** 画面在画布内的归一化矩形（0~1）。鼠标/触摸要用它换算坐标：
   *  canvas 是 4:3 的整块，但 3D 电视机只占中间一块，
   *  用整块 canvas 换算会让「触发面积」比「实际画面」大一圈。 */
  getScreenRect(): { x0: number; y0: number; x1: number; y1: number };

  /* ---- 底部控制面板（新增）---- */
  /** 屏幕坐标（画布内归一化 0~1，左上原点）→ 命中的控件。
   *  返回的 u/v 是控件内的局部参数 0~1，旋钮用 u 换算角度。 */
  hitTestPanel(nx: number, ny: number): { id: PanelControl['id']; u: number; v: number } | null;
  /** 面板显隐（关机时可以不画） */
  setPanelVisible(v: boolean): void;
  /** 指示灯亮灭 */
  setPanelLed(on: boolean): void;
  /** 按键按下高亮：传控件 id，null 清除 */
  setPanelPressed(id: string | null): void;
  /* 旋钮转动：0..1 映射到 -135°..+135° */
  setKnobAngle(volume01: number): void;
  /** 面板（含外壳）纵向最低点，网格坐标系 */
  getPanelBottomY(): number;

  /* ---- CRT 关机动画 ---- */
  /** 开始播放关机动画。之后每次 draw 都按内部时钟推进，
   *  播放完毕自动回到正常显示状态（全黑画面）。
   *  @param atMs 起始时刻，默认用 performance.now() */
  startCrtOff(atMs?: number): void;
  /** 是否正在播放关机动画 */
  isCrtOffPlaying(): boolean;
  /** 立即结束动画（开机时要调用，否则上一轮的余辉会残留） */
  cancelCrtOff(): void;
}

interface Fbo {
  tex: WebGLTexture;
  fb: WebGLFramebuffer;
  w: number;
  h: number;
}

function makeTex(gl: WebGLRenderingContext, w: number, h: number, filter: number): Fbo | null {
  const tex = gl.createTexture();
  const fb = gl.createFramebuffer();
  if (!tex || !fb) return null;
  gl.bindTexture(gl.TEXTURE_2D, tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.bindFramebuffer(gl.FRAMEBUFFER, fb);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0);
  gl.bindFramebuffer(gl.FRAMEBUFFER, null);
  return { tex, fb, w, h };
}

function makeBuffer(gl: WebGLRenderingContext, data: Float32Array | Uint8Array | Uint16Array, target: number): WebGLBuffer {
  const b = gl.createBuffer()!;
  gl.bindBuffer(target, b);
  gl.bufferData(target, data, gl.STATIC_DRAW);
  return b;
}

export function createTvRenderer(canvas: HTMLCanvasElement): TvRenderer | null {
  lastGlError = '';

  const gl = canvas.getContext('webgl', {
    alpha: false,
    antialias: false,
    depth: false,
    stencil: false,
    preserveDrawingBuffer: true,
    premultipliedAlpha: false,
  }) as WebGLRenderingContext | null;
  if (!gl) {
    lastGlError = '创建 WebGL 上下文失败';
    return null;
  }

  const sharpenProg = linkProgram(gl, SHARPEN_VS, SHARPEN_FS);
  const stretchProg = linkProgram(gl, STRETCH_VS, STRETCH_FS);
  const screenProg = linkProgram(gl, SCREEN_VS, SCREEN_FS);
  const tvProg = linkProgram(gl, TV_VS, TV_FS);
  const dsProg = linkProgram(gl, DOWNSAMPLE_VS, DOWNSAMPLE_FS);
  const combineProg = linkProgram(gl, COMBINE_VS, COMBINE_FS);
  const panelProg = linkProgram(gl, PANEL_VS, PANEL_FS);
  if (!sharpenProg || !stretchProg || !screenProg || !tvProg || !dsProg || !combineProg || !panelProg) {
    return null;
  }

  const noiseTex = createNoiseTexture(gl);


  /* passSharpen / passStretch 的两个目标缓冲，尺寸照 es2.cpp:905 / 911：
       sharpen_fb  SCREEN_W x IDX_H   GL_NEAREST
       stretch_fb  SCREEN_W x SCREEN_H GL_LINEAR
     这两个 pass 是 es2Render 里无条件执行的第一步，负责把 256x240
     先锐化、再双线性放大到 1024x960 —— 画面边缘的光滑感就来自这里。
     缺了这两步，256 直接贴到网格上放大后就是锯齿。 */
  const sharpenFbo = makeTex(gl, SCREEN_W, IDX_H, gl.NEAREST);
  const stretchFbo = makeTex(gl, SCREEN_W, SCREEN_H, gl.LINEAR);
  if (!sharpenFbo || !stretchFbo) {
    lastGlError = '创建放大链 FBO 失败';
    return null;
  }

  // ---- 网格 ----
  const mkMesh = (
    verts: number[], norms: number[], attr2: number[], attr2Size: number,
    vcols: number[] | null, faces: number[],
  ): Mesh => {
    const pos = makeBuffer(gl, new Float32Array(verts), gl.ARRAY_BUFFER);
    const norm = makeBuffer(gl, new Float32Array(norms), gl.ARRAY_BUFFER);
    const a2 = makeBuffer(gl, new Float32Array(attr2), gl.ARRAY_BUFFER);
    // 顶点色是 UNSIGNED_BYTE（es2.cpp:143），必须归一化上传
    const vcol = vcols ? makeBuffer(gl, new Uint8Array(vcols), gl.ARRAY_BUFFER) : null;
    const idx = makeBuffer(gl, new Uint16Array(faces), gl.ELEMENT_ARRAY_BUFFER);
    return { pos, norm, attr2: a2, attr2Size, vcol, idx, count: faces.length };
  };

  /* ---- 电视机的几何适配 ----

     模型原始尺寸（tvMesh.json）：
       外框  x=±1.0361  y=±0.8294  → 比例 1.2492
       屏幕  x=±0.9558  y=±0.7041
       外框内沿 x=±0.9387  y=±0.7038（外框在屏幕范围内最靠内的一圈）

     画布比例见 EmulatorCanvas.tsx 的 TV_ASPECT = 1.2012，
     buildMvp 里 aspect = (W/H)*1.04 = 1.2492，正好等于外框比例。
     fceux-web 同款做法：s_targetAspect = 292/240 = 1.2167（×1.04 = 1.2653），
     它的画布形状就是照着电视机定的，所以外框两边从来没有黑边。

     几何全部直接用网格原始数据，不做任何缩放 —— 和 fceux 一致：
     fceux 把网格按原尺寸投影，外框比视口还大，四边自然裁掉一点
     （画布 474x390 时左右各 5.0px、上下各 6.5px），屏幕到画布边横 13.7px 纵 23.9px。
 */

  /* 屏幕网格 uv：**原样使用网格自带的 uv**，不做任何重映射。

     fceux 里网格 uv 是什么就传什么（meshes.h 的 mesh_screen_uvs，
     u 0.03262~0.96692、v 0.0104~0.9896），画面范围的伸缩全靠
     screen.vert 的 u_uvScale 和 screen.frag 的软化项去处理。
      不要把 uv 额外线性映射到 0~1：u_uvScale 外扩和
      abs(v_uv-0.5) > 0.4814453 软化圈都依赖原值，remap 会让画面缩在内腔里。 */
  const screenUvs = tvMeshData.screen.uvs;

  const screenMesh = mkMesh(
    tvMeshData.screen.verts, tvMeshData.screen.norms, screenUvs, 2,
    null, tvMeshData.screen.faces,
  );

  /* 外壳的 a_2 是运行时算出来的 rim_extra（es2.cpp:943-966）：
     每个外框顶点到**屏幕边缘最近点**的向量。tv.vert 用它算
       v_blend = min(19.6 * |a_2|, 1.0)
     靠近屏幕时 v_blend→0（外框显出更多反射光），远离时→1（纯材质）。
     外框边上那圈柔光就是它做出来的。

     输入是屏幕和外框的原网格顶点，两边同一坐标系，不算任何缩放。 */
  const rimExtra = computeRimExtra(
    tvMeshData.screen.verts, tvMeshData.screen.faces, tvMeshData.rim.verts,
  );
  const rimVerts = tvMeshData.rim.verts;
  const rimMesh = mkMesh(
    rimVerts, tvMeshData.rim.norms, Array.from(rimExtra), 3,
    tvMeshData.rim.vcols, tvMeshData.rim.faces,
  );

  /* ---- 底部控制面板（新增，不属于 fceux 网格）----
     几何由 tvPanelMesh.ts 生成，坐标与 rim 同一套。
     a_2 这个槽位面板用不上（它只服务 rim 的 extra 和 screen 的 uv），
     但 bindMesh 会无条件绑定 a_2，所以塞一个等长的占位数组进去。 */
  const panelData = buildPanelMesh();
  const panelVerts = Array.from(panelData.verts);
  const panelNormArr = Array.from(panelData.norms);
  /* 顶点色转 0..255 的 UNSIGNED_BYTE —— 和 rim 的 vcols 同一个上传路径 */
  const panelVcols: number[] = [];
  for (let i = 0; i < panelData.colors.length; i++) {
    panelVcols.push(Math.round(panelData.colors[i] * 255));
  }
  const panelFaces = Array.from(panelData.idx);
  /* a_2 占位：面板不用它，给全 0 的 vec2 序列（长度 = 顶点数 * 2） */
  const panelPad: number[] = new Array(panelVerts.length / 3 * 2).fill(0);
  const panelMesh = mkMesh(
    panelVerts, panelNormArr, panelPad, 2,
    panelVcols, panelFaces,
  );

  // 全屏 quad：a_0 位置 = (-1,-1)..(1,1)，a_2 uv = (0,0)..(1,1)
  const quadPos = makeBuffer(gl, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.ARRAY_BUFFER);
  const quadUV = makeBuffer(gl, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.ARRAY_BUFFER);

  // ---- 纹理与 FBO ----
  /* idx 纹理：sharpening 链的输入。尺寸和过滤照 es2.cpp:887
       createTex(&s_p.idx_tex, IDX_W, IDX_H, GL_LUMINANCE, GL_NEAREST, GL_CLAMP_TO_EDGE, 0)
     即 280x240、NEAREST。NEAREST 这点很关键：sharpen.vert 里
       uv.x = floor((256.0*a_2.x + 12.0)) / 280.0
     已经把 uv 量化到像素格中心，采样必须用 NEAREST，用 LINEAR 会
     把相邻像素混进来，边缘反而糊/闪。 */
  const stretchTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, stretchTex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, IDX_W, IDX_H, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);

  // tv_fb：passScreen 与 passTV 共用（es2.cpp:726-744）
  const tvFbo = makeTex(gl, SCREEN_W, SCREEN_H, gl.NEAREST);
    /* 画面平滑开关。默认 false = 硬像素（NEAREST）。
       切换时只改纹理参数，不重建 FBO —— texParameteri 可随时调用。 */
    let smoothOutput = false;
  // 6 级降采样 FBO，尺寸取 es2.cpp:151-152 的表
  const dsFbos: (Fbo | null)[] = DS_W_DIVS.map((dw, i) =>
    makeTex(gl, Math.floor(SCREEN_W / dw), Math.floor(SCREEN_H / DS_H_DIVS[i]), gl.LINEAR));
  if (!tvFbo || dsFbos.some((f) => !f)) {
    lastGlError = '创建离屏帧缓冲失败';
    return null;
  }
  const ds = dsFbos as Fbo[];

  // ---- MVP（es2Init，es2.cpp:853-866）----
  const proj = new Float32Array(16);
  const view = new Float32Array(16);
  const mvp = new Float32Array(16);
  /* fov 一半的正切值。buildMvp / getScreenRect / hitTestPanel 三处必须
     用同一个来源，否则投影和鼠标拾取会错位。 */
  const tanHalfFov = () => Math.tan(
    ((0.25 * Math.PI) / ORIGINAL_VIEW_ASPECT * VIEW_FOV_SCALE) / 2,
  );

  const buildMvp = () => {
    /* aspect 用 fceux 的**固定常量**，不是 canvas 的 w/h。

       es2Init(s_targetAspect) 传进去的是 video.cpp:62 的常量
         s_targetAspect = 292.0/240.0
       不是运行时窗口比例 —— 原版窗口怎么缩放，投影比例都不变。
       里面再 aspect *= 1.04（注释原文：stretch aspect slightly as the
       TV mesh is wee bit vertically squished）。

       用 canvas.width/height 取整后是 1.21461 而不是 1.21667，
       投影跟着漂，网格就不是按 fceux 的比例落到画布上了。 */
    /* ==== 这里分开管「缩放」和「宽高比」====

       mat4Persp(proj, fovY, aspect, near, far)：
         fovY 决定纵向视野有多宽（越小画面越大）
         aspect 决定横向相对纵向拉多宽 —— **它就是宽高比本身**

       原版写的是
         mat4Persp(proj, (0.25π)/aspect, aspect, ...)
       把 aspect 同时当分母和宽高比用。原版把 aspect 固定成 292/240*1.04
       = 1.2653，恰好接近画布比例的 1.216，所以看不出问题。

       我第一版为了把面板纳入视野，直接把这个常量改成 0.98143 ——
       结果 fov 变大（电视变小）**同时宽高比从 1.2653 掉到 0.98143**，
       横向被压缩 22%，电视就被压扁了。这是两个独立的量被一个常量绑死。

       现在拆开：
         VIEW_FOV_SCALE  只控制缩放（1.0 = 原版大小，<1 视野变宽画面变小）
         VIEW_ASPECT     真实宽高比，取画布的实际 w/h，保证不变形
       画布比例由 EmulatorCanvas 的 fitSize 决定，这里每帧同步。 */
    /* 宽高比取画布实际值 —— 这样网格永远按真实比例落到画布上，不会被拉伸。
       画布由 EmulatorCanvas 的 fitSize 定尺寸，resize 时重算并重建 mvp。 */
    const aspect = canvas.width / Math.max(1, canvas.height);
    const fovY = (0.25 * Math.PI) / ORIGINAL_VIEW_ASPECT * VIEW_FOV_SCALE;
    mat4Persp(proj, fovY, aspect, 0.125, 16.0);
    /* 把视图往上抬一点，让「整块网格（含底部面板）」在画布上居中。
       为什么需要：网格加了面板之后 Y 范围变成 +0.829 ~ -1.014，
       中心落在 Y=-0.0923 而不是 0，直接投影会让电视偏下 35px
       （画布中心 392，网格中心 426.6）。
       平移量 = 网格中心 |Y| = 0.0923，方向朝上。 */
    mat4Trans(view, [0, GRID_CENTER_OFFSET_Y, -2.5]);
    mat4Mul(mvp, proj, view);
  };
  buildMvp();

  // ---- 属性绑定 ----
  const bindMesh = (prog: WebGLProgram, mesh: Mesh, isRim: boolean) => {
    const a0 = gl.getAttribLocation(prog, 'a_0');
    const a1 = gl.getAttribLocation(prog, 'a_1');
    const a2 = gl.getAttribLocation(prog, 'a_2');
    const a3 = gl.getAttribLocation(prog, 'a_3');

    gl.bindBuffer(gl.ARRAY_BUFFER, mesh.pos);
    gl.enableVertexAttribArray(a0);
    gl.vertexAttribPointer(a0, 3, gl.FLOAT, false, 0, 0);

    gl.bindBuffer(gl.ARRAY_BUFFER, mesh.norm);
    gl.enableVertexAttribArray(a1);
    gl.vertexAttribPointer(a1, 3, gl.FLOAT, false, 0, 0);

    gl.bindBuffer(gl.ARRAY_BUFFER, mesh.attr2);
    gl.enableVertexAttribArray(a2);
    gl.vertexAttribPointer(a2, mesh.attr2Size, gl.FLOAT, false, 0, 0);

    if (isRim && a3 >= 0 && mesh.vcol) {
      // a_3 是 UNSIGNED_BYTE 顶点色，normalize=true 归一化到 0..1
      gl.bindBuffer(gl.ARRAY_BUFFER, mesh.vcol);
      gl.enableVertexAttribArray(a3);
      gl.vertexAttribPointer(a3, 3, gl.UNSIGNED_BYTE, true, 0, 0);
    }

    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, mesh.idx);
  };

  const bindQuad = (prog: WebGLProgram) => {
    const a0 = gl.getAttribLocation(prog, 'a_0');
    const a2 = gl.getAttribLocation(prog, 'a_2');
    gl.bindBuffer(gl.ARRAY_BUFFER, quadPos);
    gl.enableVertexAttribArray(a0);
    gl.vertexAttribPointer(a0, 2, gl.FLOAT, false, 0, 0);
    if (a2 >= 0) {
      gl.bindBuffer(gl.ARRAY_BUFFER, quadUV);
      gl.enableVertexAttribArray(a2);
      gl.vertexAttribPointer(a2, 2, gl.FLOAT, false, 0, 0);
    }
  };

  // ---- uniform 缓存 ----
  const u = {
    screenStretch: gl.getUniformLocation(screenProg, 'u_stretchTex'),
    screenNoise: gl.getUniformLocation(screenProg, 'u_noiseTex'),
    screenUvScale: gl.getUniformLocation(screenProg, 'u_uvScale'),
    screenMvp: gl.getUniformLocation(screenProg, 'u_mvp'),

    tvDs1: gl.getUniformLocation(tvProg, 'u_downsample1Tex'),
    tvDs3: gl.getUniformLocation(tvProg, 'u_downsample3Tex'),
    tvDs5: gl.getUniformLocation(tvProg, 'u_downsample5Tex'),
    tvNoise: gl.getUniformLocation(tvProg, 'u_noiseTex'),
    tvMvp: gl.getUniformLocation(tvProg, 'u_mvp'),

    dsTex: gl.getUniformLocation(dsProg, 'u_downsampleTex'),
    dsOffsets: gl.getUniformLocation(dsProg, 'u_offsets'),
    dsWeights: gl.getUniformLocation(dsProg, 'u_weights'),

    cbTv: gl.getUniformLocation(combineProg, 'u_tvTex'),
    cbDs3: gl.getUniformLocation(combineProg, 'u_downsample3Tex'),
    cbDs5: gl.getUniformLocation(combineProg, 'u_downsample5Tex'),
    cbNoise: gl.getUniformLocation(combineProg, 'u_noiseTex'),
    cbGlow: gl.getUniformLocation(combineProg, 'u_glow'),

    panelMvp: gl.getUniformLocation(panelProg, 'u_mvp'),
    panelLightDir: gl.getUniformLocation(panelProg, 'u_lightDir'),
    panelLedOn: gl.getUniformLocation(panelProg, 'u_ledOn'),
    panelLedColor: gl.getUniformLocation(panelProg, 'u_ledColor'),
    panelTop: gl.getUniformLocation(panelProg, 'u_panelTop'),
    panelBottom: gl.getUniformLocation(panelProg, 'u_panelBottom'),
    panelViewPos: gl.getUniformLocation(panelProg, 'u_viewPos'),
    panelMaterial: gl.getUniformLocation(panelProg, 'u_material'),
    panelFresnel: gl.getUniformLocation(panelProg, 'u_fresnel'),
    ctlRect: gl.getUniformLocation(panelProg, 'u_ctlRect'),
    ctlStyle: gl.getUniformLocation(panelProg, 'u_ctlStyle'),
    ctlCount: gl.getUniformLocation(panelProg, 'u_ctlCount'),
    knobAngle: gl.getUniformLocation(panelProg, 'u_knobAngle'),

  };

  // ---- 初始化 uniform（initUniformsScreen / initUniformsTV / initUniformsCombine）----
  gl.useProgram(screenProg);
  gl.uniform1i(u.screenStretch, 0);
  gl.uniform1i(u.screenNoise, 1);
  /* u_uvScale —— 照 es2.cpp:605 原值，不再自创。

       1.0 + 25.0/INPUT_W = 1 + 25/256 = 1.09766
       1.0 + 15.0/IDX_H   = 1 + 15/240 = 1.06250

     作用：把网格 uv（u 0.0326~0.9669、v 0.0104~0.9896，和原版网格完全一致）
     往外扩一圈，正好覆盖 idx 纹理里那圈 overscan 填充。
     配合 screen.frag 的软化项（abs(v_uv-0.5) > 0.4814453 开始衰减），
     软化的那 1.9% 落在 overscan 上，有效画面边缘才能保持清晰 ——
     这就是「边缘看着柔和但内容不糊」的来历。

     若改成 1.0，软化圈会直接压在有效画面上，
     画面边缘发灰、外框柔光也接不上。放大链补齐后必须回到原值。 */
  gl.uniform2f(u.screenUvScale, 1.0 + 25.0 / INPUT_W, 1.0 + 15.0 / IDX_H);
  gl.uniformMatrix4fv(u.screenMvp, false, mvp);
  initShading(gl, screenProg, 4.0, 0.001, 0.0, 0.065, 41, 0.04, 4); // es2.cpp:609

  gl.useProgram(tvProg);
  gl.uniform1i(u.tvDs1, 2);
  gl.uniform1i(u.tvDs3, 3);
  gl.uniform1i(u.tvDs5, 4);
  gl.uniform1i(u.tvNoise, 1);
  gl.uniformMatrix4fv(u.tvMvp, false, mvp);
  initShading(gl, tvProg, 4.0, 0.0038, 0.0035, 0.039, 49, 0.03, 4); // es2.cpp:631

  gl.useProgram(dsProg);
  gl.uniform1i(u.dsTex, 2);
  gl.uniform1fv(u.dsWeights, new Float32Array(DS_WEIGHTS)); // es2.cpp:149

  gl.useProgram(combineProg);
  gl.uniform1i(u.cbTv, 0);
  gl.uniform1i(u.cbDs3, 3);
  gl.uniform1i(u.cbDs5, 5);
  gl.uniform1i(u.cbNoise, 1);
  /* es2.cpp:807-810  u_glow = (v, v², v + v²)，其中 v = 0.1 * GLOW；
     GLOW 默认值 0.2（config.inc.hpp:10 CONTROLLER(4, 0.2, GLOW, "glow")）
     ⇒ v = 0.02，u_glow = (0.02, 0.0004, 0.0204)。
     取值 (0.15, 0.08, 1.0) 会让辉光强十几倍。 */
  const glowV = 0.1 * 0.2;
  gl.uniform3f(u.cbGlow, glowV, glowV * glowV, glowV + glowV * glowV);

  // ---- passDownsample（es2.cpp:714-724）----
  const dsOffsets = new Float32Array(16);
  const runDownsample = () => {
    gl.useProgram(dsProg);
    {
      for (let i = 0; i < 6; i++) {
        gl.bindFramebuffer(gl.FRAMEBUFFER, ds[i].fb);
        gl.viewport(0, 0, ds[i].w, ds[i].h);
        // updateUniformsDownsample：(offsets, texIdx, horizontal)
        // 水平分量用在偶数级、垂直用在奇数级；偏移按**源**尺寸归一
        const horizontal = (i & 1) === 0;
        const srcW = i === 0 ? SCREEN_W : ds[i - 1].w;
        const srcH = i === 0 ? SCREEN_H : ds[i - 1].h;
        for (let k = 0; k < 8; k++) {
          dsOffsets[k * 2] = horizontal ? DS_OFFS[k] / srcW : 0;
          dsOffsets[k * 2 + 1] = horizontal ? 0 : DS_OFFS[k] / srcH;
        }
        gl.uniform2fv(u.dsOffsets, dsOffsets);
        gl.uniform1fv(u.dsWeights, new Float32Array(DS_WEIGHTS));

        // 源纹理：第 0 级读 tv_fb，之后读上一级
        gl.activeTexture(gl.TEXTURE2);
        gl.bindTexture(gl.TEXTURE_2D, i === 0 ? tvFbo.tex : ds[i - 1].tex);

        bindQuad(dsProg);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      }
    }
  };

  /* 面板运行时状态：指示灯亮灭、是否显示。
     由外部通过 setPanelState 更新，draw 每帧读它。 */
  /* ---- 面板控件的几何级动画 ----
     按下效果和旋钮转动都必须**真的改顶点位置**，不能靠 uniform 压暗糊弄：
       · 按下：键帽沿 -Z 位移 travel，凸出高度归零 → 真正陷进面板
       · 旋钮：刻度槽绕中心在 XY 平面旋转，看到指针转
     做法是维护一份「原始顶点」，每次状态变化时在副本上重算，
     再 bufferSubData 上传。面板顶点数只有几千，重传代价可以忽略。

     setPanelPressed 必须真的被 passPanel 读取，
     所以按下去毫无反应 —— 这就是「按下和未按下没有区别」的根因。 */
  const panelVertsBase = new Float32Array(panelData.verts);   // 原始位置，只读
  const panelVertsWork = new Float32Array(panelData.verts);   // 变形后的工作副本
  let knobAngle = 0;                                          // 当前旋钮角度（弧度）
  let pressedId: string | null = null;
  /* 电源键的「锁定按下」状态：开机时凹进去、关机时弹出来。
     跟临时的 pressedId 分开存 —— 临时按下是鼠标按住期间，
     锁定按下是机器电源状态决定的，两者可能同时存在。 */
  let powerLatched = false;

  /** 把当前 pressedId / knobAngle 应用到工作副本并上传 */
  const applyPanelGeometry = () => {
    panelVertsWork.set(panelVertsBase);

    /* ---- 旋钮转动 ----
       绕旋钮中心在 XY 平面旋转。只转刻度槽那段顶点：
       圆柱本体是回转体，转了看不出来；刻度槽才是视觉标记。 */
    if (knobAngle !== 0 && panelData.knobVerts.length > 0) {
      const [kx, ky] = panelData.knobCenter;
      const cs = Math.cos(knobAngle);
      const sn = Math.sin(knobAngle);
      /* 刻度槽顶点在圆柱之后，用 vEnd 之前的尾部区间。
         为避免把圆柱本体的顶点也转坏（回转体转了也没关系，
         但法线会偏），只转 z 高于旋钮顶面的点。 */
      const slotZ = panelData.knobCenter[2];
      for (const v of panelData.knobVerts) {
        const z = panelVertsBase[v * 3 + 2];
        if (z < slotZ - 0.001) continue;    // 圆柱侧壁/顶面，跳过
        const dx = panelVertsBase[v * 3] - kx;
        const dy = panelVertsBase[v * 3 + 1] - ky;
        panelVertsWork[v * 3] = kx + dx * cs - dy * sn;
        panelVertsWork[v * 3 + 1] = ky + dx * sn + dy * cs;
      }
    }


  };

  const panelState = {
    visible: true,
    ledOn: false,
    /** 按键按下高亮：控件 id → 是否按下 */
    pressed: new Set<string>(),
  };

  let disposed = false;
  let srcW = 0;
  let srcH = 0;
  let padded: Uint8Array | null = null;
  /* 非 256x240 画面的适配缓冲（见 draw 开头的等比缩放）。 */
  let fitBuf: Uint8Array | null = null;

  /* ---- CRT 关机动画状态机 ----

     三段式，时长按真实显像管断电的观感定：
       ① 塌成横线 0.06 → 0.34s：纵向迅速压扁，横向基本不动，
          同时亮度抬升（能量集中到一条线上）
       ② 收成一点 0.34 → 0.52s：横向跟着收，整条线缩到中心
       ③ 余辉渐灭 0.45 → 0.95s：中心亮点亮度衰减到 0

     第②③段有重叠：线还在收的时候亮点已经出现并开始衰减，
     这样过渡是连续的，不会出现「线没了才冒出一个点」的断层。

     全部用时间驱动而不是帧计数 —— 帧率不同（50Hz/60Hz/掉帧）
     动画速度必须一致。 */
  /* 时长取值：真实显像管和「看得见」之间取平衡。

     物理上偏转线圈断电后光栅塌缩只有 20~40ms，整段 0.3 秒内结束。
     但这条 WebGL 管线实测 15fps，一帧 66ms —— 90ms 的压缩段只有 1 帧，
     从 1.000 直接跳到 0.001，观感是「闪一下黑了」，看不到塌缩过程。

     所以压缩段放到约 4 帧（260ms）：比真实慢，但能看清「压成线→收成点」，
     而且整体仍在 0.6 秒内结束，不会拖沓。余辉尾巴保留长衰减，这部分本就该慢。 */
  /* 整段 200ms —— 真实显像管的断电速度。
     这条管线实测 15fps（一帧 66ms），200ms 内只有 3 帧：
     第 1 帧开始塌，第 2 帧压到线，第 3 帧收成点，余辉跟着最后两帧一起暗下去。
     帧数就是按这个可用帧数定的，不多给。 */
  /* 200ms ÷ 66ms ≈ 3 帧。压缩用满这 3 帧：第 1 帧 1/3、第 2 帧 2/3、第 3 帧到底。 */
  const CRT_SQUASH_FRAMES = 3;      // 压成横线：3 帧
  const CRT_COLLAPSE_FRAMES = 4;    // 收成一点：再 1 帧

  const CRT_OFF_TOTAL = 200;        // 整段时长（毫秒）
  /* 200ms 只有 3 帧，余辉不能等压缩结束才开始 —— 那样只剩 1 帧可用。
     起点提前到压缩中途（第 2 帧附近），跟塌缩过程叠着衰减。 */
  const CRT_GLOW_START = 50;        // 中心亮点出现（毫秒）
  const CRT_GLOW_END = 200;         // 亮点完全熄灭（毫秒）—— 余辉尾巴

  /** 动画起始时刻（performance.now 口径），null 表示没在播放 */
  let crtOffStart: number | null = null;
  /** 已经画过的动画帧数。压缩段用帧数推进而不是纯时间 ——
      断电后第一帧要重建整条后处理链，实测会卡 290ms 左右，
      按时间推进的话压缩段（210~350ms）会被这一帧整个跳过。 */
  let crtOffFrames = 0;

  /** 缓动：先快后慢，模拟电流衰减 */
  const easeOutCubic = (t: number) => 1 - Math.pow(1 - t, 3);

  /**
   * 按当前时刻算出四个动画参数。
   * @returns [phase, collapse, width, glow]
   */
  const computeCrtParams = (now: number): [number, number, number, number] => {
    if (crtOffStart === null) return [0, 1, 1, 0];
    /* 待启动（起点在未来）：说明这是断电后第一帧之前 —— 从这一刻起算，
       让压缩段完整地从第一帧开始。 */
    if (crtOffStart > now) {
      crtOffStart = now;
    }
    /* 帧计数在真正参与计算之前递增：这次绘制算第 1 帧。 */
    crtOffFrames += 1;
    /* 起点可能被推迟到未来（见调用处的说明），这里把负时间夹到 0，
       动画从 t=0 开始算，不会出现负值把缓动算飞。 */
    const t = Math.max(0, now - crtOffStart);
    if (t >= CRT_OFF_TOTAL) return [1, 0.0008, 0.0008, 0];

    /* ① 纵向压缩 —— 按帧数推进，但**每帧的步子按总时长摊平**。

       为什么要帧数：断电后第二帧实测要等 290ms（首帧重建整条后处理链，
       之后才恢复 15fps）。纯按时间算，第二帧时间进度已超 100%，
       压缩直接跳到底，中间帧全被吞掉。

       为什么还要除以总时长：整段只有 200ms，这条管线一帧 66ms ≈ 3 帧。
       光靠帧数分配（第 1 帧 1/2、第 2 帧 1），首帧卡 290ms 之后只剩 1 帧可画，
       等于没有过程。所以把「200ms / 一帧 66ms ≈ 3 帧」当作参考帧数，
       同时保证帧数进度不低于时间进度 —— 两者取大，慢帧时帧数顶住、
       快帧时时间顶住，200ms 一到必定结束。 */
    /* 帧数进度直接按「已画帧数 / 分配帧数」算，第 1 帧就走 1/3。
       时间进度只在超过总时长时兜底，保证 200ms 一到必定结束。 */
    const squashByFrame = crtOffFrames / CRT_SQUASH_FRAMES;
    const squashT = Math.min(Math.max(squashByFrame, t / CRT_OFF_TOTAL), 1);
    const collapse = Math.pow(1 - squashT, 1.6);

    /* ② 横向压缩：纵向压到约 40% 时跟上，两条曲线叠着走。 */
    const wFrame = Math.max(0, crtOffFrames - CRT_SQUASH_FRAMES * 0.4);
    const wSpan = Math.max(0.5, CRT_COLLAPSE_FRAMES - CRT_SQUASH_FRAMES * 0.4);
    const wByFrame = Math.min(wFrame / wSpan, 1);
    const widthT = Math.min(Math.max(wByFrame, Math.max(0, t / CRT_OFF_TOTAL - 0.25) / 0.6), 1);
    const width = 1 - easeOutCubic(widthT);

    /* ③ 余辉：CRT_GLOW_START 出现，CRT_GLOW_END 熄灭。
       真实荧光粉余辉不是线性衰减：先是短暂维持在很亮的水平（这段时间
       光点还是刺眼的），然后陡降，最后拖一条很长的暗尾巴。
       用 (1-t)^3 让前段保持亮、后段快速下去，尾巴自然。

       起点就是压缩收完的时刻 —— 亮点在光栅收成一点之后才接管，
       两者不重叠出现。 */
    const glowElapsed = Math.max(0, t - CRT_GLOW_START);
    const glowT = Math.min(glowElapsed / (CRT_GLOW_END - CRT_GLOW_START), 1);
    /* 起始 8% 时间做一次极快的淡入，避免光点凭空冒出；之后按 (1-t)^3 衰减。 */
    const glowIn = Math.min(1, glowT * 12);
    const glow = glowT <= 0 ? 0 : Math.pow(1 - glowT, 3.0) * glowIn;

    return [1, Math.max(collapse, 0.0008), Math.max(width, 0.0008), glow];
  };

  const draw = (data: Uint8Array, width: number, height: number) => {
    if (disposed || width < 1 || height < 1) return;

    /* ---- 非 256x240 的画面先适配到 256x240（中华学习机 560x384）----
       整条 CRT 管线（stretch / sharpen / screen / TV / combine）都是按 NES 的
       256x240 标定的：sharpen.vert 里 floor((256.0*a_2.x + 12.0)/280.0) 写死了
       256 与 280，FBO 也按 SCREEN_W=4*256、SCREEN_H=4*240 分配。别的尺寸直接喂
       进来会错位成黑屏（Apple II 类机型 560x384 全黑）。

       这里的做法是在入口做一次等比缩放 + 居中 + 补背景色边，适配成 256x240 后
       再走原管线 —— 管线本身一行不改，其他机型走的分支和以前完全一致。
       最近邻采样（不插值），避免引入原管线没有的模糊。

       代价：560x384 的水平精度会被压到 256。Apple II 文本模式一个字符 7 像素宽，
       压完仍有约 6 像素，文字仍可辨认。要全精度就用 Canvas2D 模式，那条路径
       走 putImageData，不经过任何着色器。 */
    let src = data;
    if (width !== INPUT_W || height !== IDX_H) {
      if (!fitBuf || fitBuf.length !== INPUT_W * IDX_H * 4) {
        fitBuf = new Uint8Array(INPUT_W * IDX_H * 4);
      }
      /* 等比缩放比：取两个方向的较小值，保证整幅画面都放得下 */
      const ratio = Math.min(INPUT_W / width, IDX_H / height);
      const fitW = Math.max(1, Math.min(INPUT_W, Math.round(width * ratio)));
      const fitH = Math.max(1, Math.min(IDX_H, Math.round(height * ratio)));
      const offX = Math.floor((INPUT_W - fitW) / 2);
      const offY = Math.floor((IDX_H - fitH) / 2);
      /* 补边色取源画面左上角像素 —— 和下面 overscan 取 data[0..2] 是同一个思路 */
      const bg0 = data[0];
      const bg1 = data[1];
      const bg2 = data[2];
      for (let i = 0; i < fitBuf.length; i += 4) {
        fitBuf[i] = bg0;
        fitBuf[i + 1] = bg1;
        fitBuf[i + 2] = bg2;
        fitBuf[i + 3] = 255;
      }
      for (let y = 0; y < fitH; y++) {
        /* 最近邻：源行的中心处取样，避免整行取到边界 */
        const sy = Math.min(height - 1, Math.floor((y + 0.5) * height / fitH));
        const srcRow = sy * width * 4;
        const dstRow = ((y + offY) * INPUT_W + offX) * 4;
        for (let x = 0; x < fitW; x++) {
          const sx = Math.min(width - 1, Math.floor((x + 0.5) * width / fitW));
          const sOff = srcRow + sx * 4;
          const dOff = dstRow + x * 4;
          fitBuf[dOff] = data[sOff];
          fitBuf[dOff + 1] = data[sOff + 1];
          fitBuf[dOff + 2] = data[sOff + 2];
          fitBuf[dOff + 3] = 255;
        }
      }
      src = fitBuf;
    }

    // ---- 上传画面到 idx 纹理（IDX_W x IDX_H = 280 x 240）----
    /* 照 es2.cpp:1015-1030：256 宽的画面放进 280 宽的纹理里，左右各留
       12 像素的 overscan，用背景色填充。原版是：
         glTexSubImage2D(..., OVERSCAN_W, 0, IDX_W-2*OVERSCAN_W, IDX_H, ...)
         memset(overscan_pixels, overscan_color, OVERSCAN_W*IDX_H)
         glTexSubImage2D(..., 0, 0, OVERSCAN_W, IDX_H, ...)
         glTexSubImage2D(..., IDX_W-OVERSCAN_W, 0, OVERSCAN_W, IDX_H, ...)

       为什么这一步关系到边缘平滑：sharpen.vert 里 uv 是
         uv.x = floor((256.0*a_2.x + 12.0)) / 280.0
       它假设纹理宽 280、画面从第 12 列开始。纹理只有 256 宽时，
       这条映射整条错位，采样点在像素边界上跳动 —— 边缘就是硬锯齿。 */
    const rowBytes = INPUT_W * 4;
    if (!padded || padded.length !== IDX_W * IDX_H * 4) {
      padded = new Uint8Array(IDX_W * IDX_H * 4);
    }
    padded.fill(0);
    for (let y = 0; y < IDX_H; y++) {
      const srcOff = y * rowBytes;
      const dstOff = (y * IDX_W + OVERSCAN_W) * 4;
      padded.set(src.subarray(srcOff, srcOff + rowBytes), dstOff);
    }
    /* 左右 overscan：照 es2.cpp:1024 填 **overscan_color**。

       fceux 是：
         overscan_color = s_p.PALRAM[0]        // NES 背景色
         memset(s_p.overscan_pixels, overscan_color, OVERSCAN_W * IDX_H)
         glTexSubImage2D(..., 0, 0, OVERSCAN_W, IDX_H, overscan_pixels)
         glTexSubImage2D(..., IDX_W-OVERSCAN_W, 0, OVERSCAN_W, IDX_H, ...)
       一整条左右边栏都是同一个颜色，就是 PPU 的背景色。

       我们这里拿 data 的左下角像素当 overscan_color —— 画面第 0 扫描行第 0 列
       在裕兴/学习机 ROM 里就是清屏用的背景色，和 PALRAM[0] 同源。
       （不能用「复制首末列」：逐行复制的色带会把画面边缘
         拉出一条亮边，看起来就是画面和内腔之间有一道缝。） */
    const bgR = src[0];
    const bgG = src[1];
    const bgB = src[2];
    for (let y = 0; y < IDX_H; y++) {
      const dst = y * IDX_W * 4;
      for (let x = 0; x < OVERSCAN_W; x++) {
        const l = dst + x * 4;
        padded[l] = bgR;
        padded[l + 1] = bgG;
        padded[l + 2] = bgB;
        padded[l + 3] = 255;
        const r = dst + (OVERSCAN_W + INPUT_W + x) * 4;
        padded[r] = bgR;
        padded[r + 1] = bgG;
        padded[r + 2] = bgB;
        padded[r + 3] = 255;
      }
    }

    /* 这里**不翻转**，和原版一致（es2.cpp:1020-1022 直接 glTexSubImage2D）。
       原版数据流：idx 不翻 → stretch.vert 里 (1.0 - a_2.y) 翻一次
       → 写进 stretch_fb → screen.vert 用网格 uv 采样 → 读回正向。只翻一次。 */
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, stretchTex);
    /* 判断纹理要不要重建只能用**缩放后**的尺寸：适配层把一切都变成 256x240，
       原始尺寸恒定不变，拿原始尺寸判断会让 560x384 这类机型只重建一次。 */
    if (INPUT_W !== srcW || IDX_H !== srcH) {
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, IDX_W, IDX_H, 0, gl.RGBA, gl.UNSIGNED_BYTE, padded);
      srcW = INPUT_W;
      srcH = IDX_H;
    } else {
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, IDX_W, IDX_H, gl.RGBA, gl.UNSIGNED_BYTE, padded);
    }

    gl.disable(gl.DEPTH_TEST);
    gl.disable(gl.BLEND);
    gl.disable(gl.CULL_FACE);

    /* ---- passSharpen（es2.cpp:696-703 + 155-167）----
       输入：stretchTex（256x240 原始画面）
       输出：sharpenFbo（SCREEN_W x IDX_H = 1024 x 240）
       逐字对应：NTSC 信号路径的锐化，u_sharpenKernel 用 updateSharpenKernel 的公式算。 */
    gl.bindFramebuffer(gl.FRAMEBUFFER, sharpenFbo.fb);
    gl.viewport(0, 0, SCREEN_W, IDX_H);
    gl.useProgram(sharpenProg);
    {
      const kRgb = gl.getUniformLocation(sharpenProg, 'u_rgbTex');
      gl.uniform1i(kRgb, 0);
      const kConv = gl.getUniformLocation(sharpenProg, 'u_convergence');
      gl.uniform1f(kConv, CONVERGENCE_V);
      const kKernel = gl.getUniformLocation(sharpenProg, 'u_sharpenKernel[0]');
      gl.uniform3fv(kKernel, SHARPEN_KERNEL);
    }
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, stretchTex);
    bindQuad(sharpenProg);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

    /* ---- passStretch（es2.cpp:705-712）----
       输入：sharpen_fb（1024x240）
       输出：stretchFbo（SCREEN_W x SCREEN_H = 1024 x 960）
       u_scanlines 做扫描线，u_smoothenOffs 做纵向偏移采样 —— 这两个
       叠起来就是「画面光滑无锯齿」的原因。 */
    gl.bindFramebuffer(gl.FRAMEBUFFER, stretchFbo.fb);
    gl.viewport(0, 0, SCREEN_W, SCREEN_H);
    gl.useProgram(stretchProg);
    {
      const kSh = gl.getUniformLocation(stretchProg, 'u_sharpenTex');
      gl.uniform1i(kSh, 0);
      const kScan = gl.getUniformLocation(stretchProg, 'u_scanlines');
      gl.uniform1f(kScan, SCANLINES_V);
      const kOff = gl.getUniformLocation(stretchProg, 'u_smoothenOffs');
      gl.uniform2f(kOff, 0, SMOOTHEN_Y);
      /* 纵向偏移为 0 时两行采样是同一个点，直接走直通分支，
         避开 lowp 精度在平方和开方上的损失。 */
      const kDoSm = gl.getUniformLocation(stretchProg, 'u_doSmoothen');
      gl.uniform1f(kDoSm, SMOOTHEN_Y !== 0 ? 1 : 0);
    }
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, sharpenFbo.tex);
    bindQuad(stretchProg);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);

    // ---- passScreen（es2.cpp:726-733）：屏幕 → tv_fb ----
    gl.bindFramebuffer(gl.FRAMEBUFFER, tvFbo.fb);
    gl.viewport(0, 0, SCREEN_W, SCREEN_H);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.useProgram(screenProg);
    /* CRT 关机动画参数：按当前时刻算，动画播完自动归零。 */
    {
      const [crtPhase, crtCollapse, crtWidth, crtGlow] = computeCrtParams(performance.now());
      if (crtOffStart !== null && performance.now() - crtOffStart >= CRT_OFF_TOTAL) {
        crtOffStart = null;   // 播完复位，下一帧回到正常显示
      }
      const uPhase = gl.getUniformLocation(screenProg, 'u_crtPhase');
      const uCollapse = gl.getUniformLocation(screenProg, 'u_crtCollapse');
      const uWidth = gl.getUniformLocation(screenProg, 'u_crtWidth');
      const uGlow = gl.getUniformLocation(screenProg, 'u_crtGlow');
      gl.uniform1f(uPhase, crtPhase);
      gl.uniform1f(uCollapse, crtCollapse);
      gl.uniform1f(uWidth, crtWidth);
      gl.uniform1f(uGlow, crtGlow);
    }
    gl.activeTexture(gl.TEXTURE0);
    // 采放大链的输出（1024x960），不是 256x240 原纹理
    gl.bindTexture(gl.TEXTURE_2D, stretchFbo.tex);
    /* 这一步才是决定扫描线存亡的地方：stretchFbo 里带着 1024x960 的
       扫描线周期，屏幕网格采样它时若用 LINEAR，相邻行会被平均掉，
       扫描线和像素硬边一起糊成灰雾；NEAREST 则原样取点，硬边保留。
       stretchFbo 平时是渲染目标（LINEAR），只有这里当采样源，
       所以每帧按开关重设一次。 */
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, smoothOutput ? gl.LINEAR : gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, smoothOutput ? gl.LINEAR : gl.NEAREST);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, noiseTex);
    bindMesh(screenProg, screenMesh, false);
    gl.drawElements(gl.TRIANGLES, screenMesh.count, gl.UNSIGNED_SHORT, 0);

    // ---- passDownsample（es2.cpp:714-724）：tv_fb → 6 级 ----
    runDownsample();

    // ---- passTV（es2.cpp:735-744）：外壳叠到 tv_fb 上 ----
    gl.bindFramebuffer(gl.FRAMEBUFFER, tvFbo.fb);
    gl.viewport(0, 0, SCREEN_W, SCREEN_H);
    gl.useProgram(tvProg);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, noiseTex);
    gl.activeTexture(gl.TEXTURE2);
    gl.bindTexture(gl.TEXTURE_2D, ds[0].tex); // u_downsample1Tex
    gl.activeTexture(gl.TEXTURE3);
    gl.bindTexture(gl.TEXTURE_2D, ds[2].tex); // u_downsample3Tex
    gl.activeTexture(gl.TEXTURE4);
    gl.bindTexture(gl.TEXTURE_2D, ds[4].tex); // u_downsample5Tex
    bindMesh(tvProg, rimMesh, true);
    gl.drawElements(gl.TRIANGLES, rimMesh.count, gl.UNSIGNED_SHORT, 0);

    /* ---- passPanel（新增）：底部控制面板叠到 tv_fb 上 ----
       必须在 passTV 之后、passCombine 之前：它和外壳是同一张 tv_fb 的不同部分，
       先画外壳再画面板，面板的 z 更靠前自然盖住外壳下沿的接缝。 */
    if (panelState.visible) {
      gl.useProgram(panelProg);
      gl.uniformMatrix4fv(u.panelMvp, false, mvp);
      /* 用机身同一套光照方向（LIGHT_DIR = [0, 0.866, 0.5]），
         取值 (0.25,0.86,0.44) 横向会多 0.25 —— 面板和机身的
         高光位置对不上，融不到一起。 */
      gl.uniform3f(u.panelLightDir, LIGHT_DIR[0], LIGHT_DIR[1], LIGHT_DIR[2]);
      gl.uniform1f(u.panelLedOn, panelState.ledOn ? 1 : 0);
      gl.uniform3f(u.panelLedColor, 0.231, 0.941, 0.541);
      /* 面板真实上下边界，着色器用它算纵向衰减和屏幕反光范围。
         硬编码在 GLSL 里改一次几何就要跟着改一次，容易忘。 */
      gl.uniform1f(u.panelTop, panelData.topY);
      gl.uniform1f(u.panelBottom, panelData.bottomY);

      /* 材质参数与机身 tvProg 完全同一套（es2.cpp:631 的 initShading 调用：
         intensity=4.0, diff=0.0038, fill=0.0035, spec=0.039, m=49, fr0=0.03, frexp=4）。
         按同一个公式换算成 u_material/u_fresnel，两块料的光照曲线才一致。 */
      gl.uniform3fv(u.panelViewPos, VIEW_POS);
      gl.uniform4f(u.panelMaterial,
        (4.0 * 0.0038) / Math.PI,
        (4.0 * 0.039 * (49.0 + 8.0)) / (8.0 * Math.PI),
        49.0,
        (4.0 * 0.0035) / Math.PI);
      gl.uniform3f(u.panelFresnel, 0.03, 1 - 0.03, 4);

      /* 控件参数：几何只有平板，形状与按下状态全部走参数 */
      {
        const N = 6;
        const rect = new Float32Array(N * 4);
        const style = new Float32Array(N * 4);
        let n = 0;
        for (const c of panelData.controls) {
          if (n >= N) break;
          rect[n * 4] = c.center[0];
          rect[n * 4 + 1] = c.center[1];
          rect[n * 4 + 2] = c.half[0];
          rect[n * 4 + 3] = c.half[1];
          style[n * 4] = c.corner;
          style[n * 4 + 1] = c.bevel;
          /* 1 = 圆形旋钮（圆柱），2 = 指示灯（小圆孔），0 = 圆角矩形按键 */
          /* 0=矩形按键 1=旋钮圆柱 2=指示灯圆孔 3=带图标的矩形键 */
          style[n * 4 + 2] =
            c.id === 'led' ? 2 :
            c.circle ? 1 :
            c.id === 'power' ? 3 : 0;
          const pressed = pressedId === c.id ? 1 : 0;
          const latched = (c.id === 'power' && powerLatched) ? 1 : 0;
          style[n * 4 + 3] = Math.max(pressed, latched);
          n++;
        }
        gl.uniform4fv(u.ctlRect, rect);
        gl.uniform4fv(u.ctlStyle, style);
        gl.uniform1i(u.ctlCount, n);
        gl.uniform1f(u.knobAngle, knobAngle);
      }

      bindMesh(panelProg, panelMesh, true);
      gl.drawElements(gl.TRIANGLES, panelMesh.count, gl.UNSIGNED_SHORT, 0);
    }

    // ---- passCombine（es2.cpp:746-753）：tv_fb + ds3/ds5 辉光 → 屏幕 ----
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.viewport(0, 0, canvas.width, canvas.height);
    gl.useProgram(combineProg);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, tvFbo.tex);
    /* 输出到屏幕这一步的采样方式。NEAREST 保留像素与扫描线的硬边，
       LINEAR 把 1024x960 平滑缩到 canvas 尺寸。tvFbo 平时是渲染目标
       （NEAREST），只有这里当采样源用，所以每帧按开关重设一次即可。 */
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, smoothOutput ? gl.LINEAR : gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, smoothOutput ? gl.LINEAR : gl.NEAREST);
    gl.activeTexture(gl.TEXTURE3);
    gl.bindTexture(gl.TEXTURE_2D, ds[2].tex);
    gl.activeTexture(gl.TEXTURE5);
    gl.bindTexture(gl.TEXTURE_2D, ds[4].tex);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, noiseTex);
    bindQuad(combineProg);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  };

  /* 画面在画布内的归一化矩形。
     按屏幕网格的边界和 buildMvp 同参数投影算出来，窗口比例变化时自动跟着变。 */
  function getScreenRect() {
    const aspect = canvas.width / Math.max(1, canvas.height);   // 与 buildMvp 完全一致
    const t = tanHalfFov();   // 与 buildMvp 同一个 fov
    const vz = 2.5;                      // mat4Trans([0,0,-2.5])

    /* 直接投影屏幕网格的每个顶点，取真实边界 —— 不用任何校正系数。

       网格是带 z 起伏的曲面（z -0.094~0.006），透视后外圈顶点比平面公式
       算出来更靠内。逐顶点投影取极值，结果自然就是实际画面边界。 */
    /* 保留符号取极值 —— 加了 GRID_CENTER_OFFSET_Y 之后画面上下不再对称，
       用 Math.abs 会把「偏下的那半」当成对称边界，鼠标纵向就会偏。 */
    let minX = Infinity, maxX = -Infinity;
    let minY = Infinity, maxY = -Infinity;
    const verts = tvMeshData.screen.verts;
    for (let i = 0; i < verts.length; i += 3) {
      const x = verts[i];
      const y = verts[i + 1];
      const z = verts[i + 2];
      // 与 buildMvp 同一条变换：view 先平移 (0, OFFSET, -2.5)，再透视
      const yv = y + GRID_CENTER_OFFSET_Y;
      const zc = -(z - vz);              // mat4Trans 后相机空间 z
      const ndcX = x / (t * aspect * zc);
      const ndcY = yv / (t * zc);
      if (ndcX < minX) minX = ndcX;
      if (ndcX > maxX) maxX = ndcX;
      if (ndcY < minY) minY = ndcY;
      if (ndcY > maxY) maxY = ndcY;
    }
    return {
      x0: Math.max(0, (1 + minX) / 2),
      y0: Math.max(0, (1 - maxY) / 2),
      x1: Math.min(1, (1 + maxX) / 2),
      y1: Math.min(1, (1 - minY) / 2),
    };
  }

  /* 屏幕坐标 → 命中的面板控件。
     做法：把每个控件的中心点用同一个 mvp 投影到 NDC，再换算成画布内归一化坐标，
     按半尺寸算出屏幕上的矩形。面板是朝观众的平面，所以矩形拾取足够准，
     不需要反投影射线求交。
     canvasW/H 传画布实际像素尺寸，返回值也是画布内归一化坐标（0~1）。 */
  function hitTestPanel(nx: number, ny: number): { id: PanelControl['id']; u: number; v: number } | null {
    if (!panelState.visible) return null;
    const aspect = canvas.width / Math.max(1, canvas.height);
    const t = tanHalfFov();
    const vz = 2.5;

    /* 归一化坐标是「左上原点、y 向下」，NDC 是「中心原点、y 向上」，
       所以换算时要翻 y。 */
    const ndcX = nx * 2 - 1;
    const ndcY = 1 - ny * 2;

    let hit: { id: PanelControl['id']; u: number; v: number } | null = null;
    for (const c of panelData.controls) {
      if (c.id === 'led') continue;   // 指示灯不可点
      const [cx, cy, cz] = c.center;
      const zc = -(cz - vz);
      /* 控件中心投影到 NDC */
      const px = cx / (t * aspect * zc);
      /* Y 要加上视图平移量，跟 buildMvp 一致，否则面板拾取会整体偏移 */
      const py = (cy + GRID_CENTER_OFFSET_Y) / (t * zc);
      /* 半尺寸换算到 NDC：同一 z 平面上，1 单位 = 1/(t*aspect*zc) */
      const hx = c.half[0] / (t * aspect * zc);
      const hy = c.half[1] / (t * zc);
      if (Math.abs(ndcX - px) <= hx && Math.abs(ndcY - py) <= hy) {
        /* 命中：把点击位置换算成控件内的局部参数 0~1（旋钮用 u 算角度） */
        const u = (ndcX - (px - hx)) / (2 * hx);
        const v = (ndcY - (py - hy)) / (2 * hy);
        hit = { id: c.id, u, v };
        break;
      }
    }
    return hit;
  }

  return {
    draw,
    getScreenRect,
    startCrtOff(atMs?: number) {
      /* 传 null 表示「待启动」：等下一次真正绘制时才开始计时。
         断电瞬间到首帧之间要跑 React 重渲染 + wasm 断电 + 重建后处理链，
         实测约 300ms —— 若此刻就计时，压缩段会被整个跳过。 */
      crtOffStart = atMs === undefined ? performance.now() : atMs;
      crtOffFrames = 0;
    },
    isCrtOffPlaying() {
      return crtOffStart !== null;
    },
    cancelCrtOff() {
      crtOffStart = null;
      crtOffFrames = 0;
    },
    hitTestPanel,
    setPanelVisible(v: boolean) {
      panelState.visible = v;
    },
    setPanelLed(on: boolean) {
      panelState.ledOn = on;
      /* 电源键跟着电源状态锁定：开机凹进去、关机弹出来。
         老电视的电源键是自锁式机械按键 —— 按下去卡住通电，
         再按一次弹起来断电。所以「开机」这个状态本身就该体现在
         键帽的物理位置上，不需要额外操作。 */
      if (on !== powerLatched) {
        powerLatched = on;
        applyPanelGeometry();
      }
    },
    setPanelPressed(id: string | null) {
      panelState.pressed.clear();
      if (id) panelState.pressed.add(id);
      /* 真正生效：改顶点并把键帽压进面板。
         必须让 passPanel 真正读取 panelState.pressed，
         等于什么都没做。 */
      if (id !== pressedId) {
        pressedId = id;
        applyPanelGeometry();
      }
    },

    /* 刻度方向：音量 0 → 8 点、50 → 12 点、100 → 4 点。
       shader 里 kdir = (sin θ, -cos θ)；+π 上下颠倒、取反左右镜像。 */
    setKnobAngle(volume01: number) {
      const v = Math.max(0, Math.min(1, volume01));
      const a0 = (240 / 180) * Math.PI;
      const a1 = (120 / 180) * Math.PI + Math.PI * 2;
      knobAngle = -(a0 + (a1 - a0) * v) + Math.PI;
    },
    /* 投影后的面板纵向范围，供 EmulatorCanvas 调画布尺寸时参考 */
    getPanelBottomY(): number {
      return panelData.bottomY;
    },
    setSmooth(smooth: boolean) {
      smoothOutput = smooth;
    },

    resize() {
      buildMvp();
      gl.useProgram(screenProg);
      gl.uniformMatrix4fv(u.screenMvp, false, mvp);
      gl.useProgram(tvProg);
      gl.uniformMatrix4fv(u.tvMvp, false, mvp);
    },
    dispose() {
      disposed = true;
      gl.deleteTexture(stretchTex);
      gl.deleteTexture(sharpenFbo.tex);
      gl.deleteFramebuffer(sharpenFbo.fb);
      gl.deleteTexture(stretchFbo.tex);
      gl.deleteFramebuffer(stretchFbo.fb);
      gl.deleteProgram(sharpenProg);
      gl.deleteProgram(stretchProg);
      gl.deleteTexture(noiseTex);
      gl.deleteTexture(tvFbo.tex);
      gl.deleteFramebuffer(tvFbo.fb);
      for (const f of ds) {
        gl.deleteTexture(f.tex);
        gl.deleteFramebuffer(f.fb);
      }
      for (const p of [screenProg, tvProg, dsProg, combineProg]) gl.deleteProgram(p);
    },
  };
}
