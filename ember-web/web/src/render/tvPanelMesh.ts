/* =========================================================================
   tvPanelMesh.ts —— 电视机底部控制面板的几何（第二版，重写）

   ==== 第一版为什么被否 ====
   第一版是「一个独立的 6 面盒子贴在 rim 下沿」，用户评价：
     「面板那么粗糙，简直无法直视」「应该要跟电视边框成为一体渲染」
     「几乎就没有任何渲染，只是个 3d 建模」

   病根：rim 根本不是盒子。读 tvMesh.json 才看清真实结构 ——
   外壳下沿（Y -0.704 → -0.829）是一整条逐层推进的圆弧倒角带：
     Y=-0.704 Z=-0.052   n=(0,+1.00,0)      正面朝上
     Y=-0.725 Z=+0.006   n=(0,+0.47,+0.88)  开始转向
     Y=-0.744 Z=+0.018   n=(0,+0.58,+0.81)
     Y=-0.761 Z=+0.032   n=(0,+0.68,+0.73)
     Y=-0.777 Z=+0.048   n=(0,+0.41,+0.91)
     Y=-0.829 Z=+0.049   n=(0,+0.02,+1.00)  正面
   每层独立法线 → 看起来是有厚度的圆润塑料壳。
   顶点色也不是纯色：rgb(223,189,162) 高光 / rgb(116,30,0) 深棕
   交替出现，那是木纹。

   ==== 这一版的做法 ====
   1. 面板从 rim 收口处（Y=-0.829, Z=+0.049）接着长，顶端复用同一种
      「逐层推进 + 独立法线」过渡带，接缝不硬拼。
   2. 面板自己的下沿也做圆弧收口，和 rim 同一种语言。
   3. 键帽是圆角矩形凸台（四角圆弧），旋钮是 32 边圆柱带顶面倒角，
      法线逐顶点给。
   4. 颜色全部走顶点色渐变，模拟塑料受光，不用平涂纯色。

   坐标约定同 rim：X 右、Y 上、Z 朝观众。
   ========================================================================= */

export interface PanelControl {
  id: 'power' | 'led' | 'volume';
  /* 控件中心（面板表面上的 x、y，z 取面板面） */
  center: [number, number, number];
  /* 半宽、半高（圆形控件两者相等 = 半径） */
  half: [number, number];
  /* 圆角半径 */
  corner: number;
  /* 倒角宽度（网格单位）：决定四条边明暗过渡的像素数 */
  bevel: number;
  /* 是否圆形（旋钮、指示灯）：着色器走圆柱解法 */
  circle: boolean;
  /* 顶点索引区间，保留给按下时做几何位移用 */
  vStart: number;
  vEnd: number;
}

export interface PanelMesh {
  verts: Float32Array;
  norms: Float32Array;
  colors: Float32Array;
  idx: Uint16Array;
  count: number;
  controls: PanelControl[];
  topY: number;
  bottomY: number;
  /* 旋钮刻度槽的原始顶点位置（供旋转时重算），以及旋钮中心 */
  knobCenter: [number, number, number];
  knobVerts: number[];
}

/* rim 下沿收口位置：圆弧带终止于 Y=-0.829 / Z=+0.049，法线朝正前 */
const RIM_EDGE_Y = -0.829;
const RIM_EDGE_Z = 0.049;

/* 面板高度与前后位置 */
const PANEL_H = 0.185;
/* 面板正面与 rim 收口齐平，机身框与面板之间不留浅槽 */
const PANEL_FACE_Z = RIM_EDGE_Z;
/* 面板半宽与 rim 最宽处相同。两者前表面 Z 一致，透视缩放相同，
   取同一个值才能左右对齐。 */
const PANEL_HALF_W = 1.0361;

/* 配色与机身同源深灰，色相中性。取值按渲染后的明度定：
   tv.vert 里 v_radiance = (a_3*a_3) * vec3(0.15,0.2,1.0)，顶点色先平方、
   再乘偏色系数，实际比原始值暗得多。上下明度差控制在 24 以内，
   整块面板才像一个整体。 */
const C_FACE_TOP: [number, number, number] = [58 / 255, 58 / 255, 60 / 255];   // 面板上沿（受光）
const C_FACE_BOT: [number, number, number] = [34 / 255, 34 / 255, 36 / 255];   // 面板下沿（暗）

/** 按比例压暗一个颜色 */
const dim = (c: [number, number, number], k: number): [number, number, number] =>
  [c[0] * k, c[1] * k, c[2] * k];

class Builder {
  verts: number[] = [];
  norms: number[] = [];
  colors: number[] = [];
  idx: number[] = [];
  controls: PanelControl[] = [];
  /* 旋钮信息：中心点 + 可旋转顶点区间，控件构建时填充 */
  knobInfo: { center: [number, number, number]; vStart: number; vEnd: number } = {
    center: [0, 0, 0], vStart: 0, vEnd: 0,
  };

  push(x: number, y: number, z: number,
       nx: number, ny: number, nz: number,
       c: [number, number, number]): number {
    const i = this.verts.length / 3;
    this.verts.push(x, y, z);
    this.norms.push(nx, ny, nz);
    this.colors.push(c[0], c[1], c[2]);
    return i;
  }

  /* ---------------------------------------------------------------------
     圆弧过渡带：沿 Y 从 yStart 走到 yEnd，同时 Z 从 zStart 推到 zEnd，
     分成 layers 片，每片独立法线（法线从「朝前」连续转到「朝下」）。
     这就是 rim 下沿的写法，面板沿用它才能跟外壳连成一体。
     --------------------------------------------------------------------- */
  roundBand(
    x0: number, x1: number,
    yStart: number, yEnd: number,
    zStart: number, zEnd: number,
    layers: number,
    cTop: [number, number, number],
    cBot: [number, number, number],
    /* 法线起始朝向：'front' 表示从朝前开始转向朝下，
       'down' 表示从朝下开始转向朝前 */
    from: 'front' | 'down',
  ) {
    for (let L = 0; L < layers; L++) {
      const t0 = L / layers;
      const t1 = (L + 1) / layers;
      /* 圆弧插值：Z 用 sin 走，比线性更像塑料倒角 */
      const e0 = Math.sin(t0 * Math.PI / 2);
      const e1 = Math.sin(t1 * Math.PI / 2);
      const y0 = yStart + (yEnd - yStart) * t0;
      const y1 = yStart + (yEnd - yStart) * t1;
      const z0 = zStart + (zEnd - zStart) * e0;
      const z1 = zStart + (zEnd - zStart) * e1;

      /* 法线：把半圆的参数角映射到 (ny, nz) */
      const ang0 = t0 * Math.PI / 2;
      const ang1 = t1 * Math.PI / 2;
      const ny0 = from === 'front' ? -Math.sin(ang0) : -Math.cos(ang0);
      const nz0 = from === 'front' ? Math.cos(ang0) : Math.sin(ang0);
      const ny1 = from === 'front' ? -Math.sin(ang1) : -Math.cos(ang1);
      const nz1 = from === 'front' ? Math.cos(ang1) : Math.sin(ang1);

      const k0 = 1 - t0; const k1 = 1 - t1;
      const cc0: [number, number, number] = [
        cTop[0] + (cBot[0] - cTop[0]) * t0,
        cTop[1] + (cBot[1] - cTop[1]) * t0,
        cTop[2] + (cBot[2] - cTop[2]) * t0,
      ];
      const cc1: [number, number, number] = [
        cTop[0] + (cBot[0] - cTop[0]) * t1,
        cTop[1] + (cBot[1] - cTop[1]) * t1,
        cTop[2] + (cBot[2] - cTop[2]) * t1,
      ];
      void k0; void k1;

      const b = this.push(x0, y0, z0, 0, ny0, nz0, cc0);
      this.push(x1, y0, z0, 0, ny0, nz0, cc0);
      this.push(x1, y1, z1, 0, ny1, nz1, cc1);
      this.push(x0, y1, z1, 0, ny1, nz1, cc1);
      this.idx.push(b, b + 1, b + 2, b, b + 2, b + 3);
    }
  }

  /** 竖直侧壁，法线朝 ±X */
  sideWall(x: number, yTop: number, yBot: number, zFront: number, zBack: number,
           nx: number, cTop: [number, number, number], cBot: [number, number, number]) {
    const b = this.push(x, yBot, zBack, nx, 0, 0, cBot);
    this.push(x, yTop, zBack, nx, 0, 0, cTop);
    this.push(x, yTop, zFront, nx, 0, 0, cTop);
    this.push(x, yBot, zFront, nx, 0, 0, cBot);
    this.idx.push(b, b + 1, b + 2, b, b + 2, b + 3);
  }

  /* ---------------------------------------------------------------------
     圆角矩形凸台（键帽）：四角圆弧轮廓，侧面 + 正面扇形三角化
     --------------------------------------------------------------------- */
  /* ---------------------------------------------------------------------
     圆角矩形凸台（键帽）—— 多层倒角版

     第一版是「直筒侧壁 + 平顶」，只有一圈轮廓，投影出来就是个亮方块。
     真实键帽（注塑件）从顶面到侧壁是**连续的圆弧过渡**，法线逐层偏转，
     所以上沿会有一条由亮到暗的窄带 —— 那是塑料件最标志性的特征。

     这里把顶面边缘做成 bevelLayers 层同心轮廓，每层：
       · 向内收缩 (bevelWidth * 层深度)
       · 抬高一点（形成顶面微微隆起的 dome 感）
       · 法线从「朝前」逐渐转到「朝前上方」，最后到侧面「朝外」
     --------------------------------------------------------------------- */
    addControl(c: PanelControl) { this.controls.push(c); }

  /** 当前已写入的顶点数，用来给控件划索引区间 */
  vertCount(): number {
    return this.verts.length / 3;
  }

  build(): PanelMesh {
    return {
      verts: new Float32Array(this.verts),
      norms: new Float32Array(this.norms),
      colors: new Float32Array(this.colors),
      idx: new Uint16Array(this.idx),
      count: this.idx.length,
      controls: this.controls,
      topY: RIM_EDGE_Y - 0.020,
      bottomY: RIM_EDGE_Y - PANEL_H,
      knobCenter: this.knobInfo.center,
      knobVerts: (() => {
        const out: number[] = [];
        for (let v = this.knobInfo.vStart; v < this.knobInfo.vEnd; v++) out.push(v);
        return out;
      })(),
    };
  }
}

export function buildPanelMesh(): PanelMesh {
  const b = new Builder();

  const yTop = RIM_EDGE_Y;                  // 接在 rim 收口处，无缝
  const yFaceTop = yTop - 0.032;            // 顶部过渡带高度（够宽才过渡得开）
  const yBottom = yTop - PANEL_H;
  const yBandTop = yBottom + 0.032;         // 下沿圆弧带起点

  /* 1) 顶部过渡：从 rim 收口过渡到面板正面，Z 齐平不做沟槽。
        7 层让法线连续，过渡像同一块塑料的折角。 */
  b.roundBand(-PANEL_HALF_W, PANEL_HALF_W,
    yTop, yFaceTop,
    PANEL_FACE_Z, PANEL_FACE_Z,
    7, C_FACE_TOP, C_FACE_TOP, 'down');

  /* 2) 面板正面大平面，上下做受光渐变 */
  {
    const bb = b.push(-PANEL_HALF_W, yBandTop, PANEL_FACE_Z, 0, 0, 1, C_FACE_BOT);
    b.push(PANEL_HALF_W, yBandTop, PANEL_FACE_Z, 0, 0, 1, C_FACE_BOT);
    b.push(PANEL_HALF_W, yFaceTop, PANEL_FACE_Z, 0, 0, 1, C_FACE_TOP);
    b.push(-PANEL_HALF_W, yFaceTop, PANEL_FACE_Z, 0, 0, 1, C_FACE_TOP);
    b.idx.push(bb, bb + 1, bb + 2, bb, bb + 2, bb + 3);
  }

  /* 3) 下沿圆弧收口：面板自己的倒角，和 rim 同一种语言 */
  b.roundBand(-PANEL_HALF_W, PANEL_HALF_W,
    yBandTop, yBottom,
    PANEL_FACE_Z, PANEL_FACE_Z - 0.006,
    /* 末端色不要压暗：着色器会平方，压暗后成黑边。收口只靠几何微退。 */
    6, dim(C_FACE_BOT, 1.15), C_FACE_BOT, 'front');

  /* 4) 左右侧壁，从面板正面退回到 rim 前表面，形成内凹感 */
  b.sideWall(-PANEL_HALF_W, yFaceTop, yBottom, PANEL_FACE_Z, RIM_EDGE_Z - 0.002,
    -1, C_FACE_TOP, C_FACE_BOT);
  b.sideWall( PANEL_HALF_W, yFaceTop, yBottom, PANEL_FACE_Z, RIM_EDGE_Z - 0.002,
     1, C_FACE_TOP, C_FACE_BOT);

  /* 5) 控件：从左到右 电源 / 指示灯 / 音量旋钮（旋钮在最右端）

     几何只画**一块平板**（比控件略大一点，保证着色器的倒角带不出界）。
     形状、四条边倒角、按下凹陷全部在 PANEL_FS 的 skeuoControl 里算。
     这样倒角的锐度是一个参数（bevel），跟层数无关，也不用堆几何。 */
  const faceZ = PANEL_FACE_Z;
  const rowY = (yFaceTop + yBandTop) / 2 - 0.004;

  /* 1px 对应的网格单位：画布 880px 宽 = 网格 2.0722 */
  const PX = 0.002355;
  let vStartMark = 0;

  /** 登记一个控件。bevelPx 用屏幕像素写，读起来直观。 */
  const addCtl = (
    id: PanelControl['id'], cx: number, cy: number,
    halfX: number, halfY: number,
    corner: number, bevelPx: number, circle = false,
  ) => {
    b.addControl({
      id, center: [cx, cy, faceZ], half: [halfX, halfY],
      corner, bevel: bevelPx * PX, circle,
      vStart: vStartMark, vEnd: b.vertCount(),
    });
  };

  /* ---- 电源键（自锁开关：按下凹进去，再按弹起来略凸） ---- */
  const powerX = -0.70;
  const POWER_HW = 0.135 / 2, POWER_HH = 0.078 / 2;
  vStartMark = b.vertCount();
  /* 不画方形几何：直角的平板边会露在着色器圆角外，键帽全由着色器画 */
  addCtl('power', powerX, rowY, POWER_HW, POWER_HH, 0.007, 4.5);

  /* ---- 指示灯（面板小圆孔，不参与按下） ----
     圆形控件不画几何：方形平板会在圆外露出方框。
     圆孔由着色器在面板底色上直接绘制。 */
  const ledX = -0.47;
  const LED_R = 0.019;
  vStartMark = b.vertCount();
  addCtl('led', ledX, rowY, LED_R, LED_R, LED_R, 0.0022, true);

  /* ---- 音量旋钮（圆柱体，带一条旋转指示槽）
     放在面板最右侧，与左端的电源键分列两端 ---- */
  const volX = 0.80;
  const VOL_R = 0.050;
  vStartMark = b.vertCount();
  addCtl('volume', volX, rowY, VOL_R, VOL_R, VOL_R, 0.0190, true);
  b.knobInfo = { center: [volX, rowY, faceZ], vStart: vStartMark, vEnd: b.vertCount() };

  return b.build();
}

