import type { PrinterPageInfo } from '../types/ember';

export function drawPrinterPage(canvas: HTMLCanvasElement, page: PrinterPageInfo) {
  const { width, height, data } = page;
  const stride = Math.ceil(width / 8);
  if (width <= 0 || height <= 0 || data == null || data.length !== stride * height) throw new Error('打印页数据不完整');
  canvas.width = width;
  canvas.height = height;
  const context = canvas.getContext('2d');
  if (!context) throw new Error('无法绘制打印页');
  const image = context.createImageData(width, height);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const color = (data[y * stride + (x >> 3)] & (0x80 >> (x & 7))) ? 0 : 255;
      const pixel = (y * width + x) * 4;
      image.data.fill(color, pixel, pixel + 3);
      image.data[pixel + 3] = 255;
    }
  }
  context.putImageData(image, 0, 0);
}

export function downloadPrint(blob: Blob, suffix: string) {
  const stamp = new Date().toISOString().replace(/[:.]/g, '-');
  const url = URL.createObjectURL(blob);
  const link = document.createElement('a');
  link.href = url;
  link.download = `ember-print-${stamp}${suffix}`;
  link.click();
  window.setTimeout(() => URL.revokeObjectURL(url), 30_000);
}

/** Package each native 1-bit bitmap as a lossless grayscale image on its own A4 page. */
export function createPrinterPdf(pages: readonly PrinterPageInfo[]): Blob {
  if (!pages.length) throw new Error('没有可保存的打印页');
  const parts: BlobPart[] = [];
  const offsets = [0];
  let length = 0;
  const encoder = new TextEncoder();
  const append = (text: string) => {
    const bytes = encoder.encode(text);
    parts.push(bytes.buffer);
    length += bytes.byteLength;
  };
  const object = (id: number, text: string, stream?: Uint8Array) => {
    offsets[id] = length;
    append(`${id} 0 obj\n${text}\n`);
    if (stream) {
      append('stream\n');
      parts.push(Uint8Array.from(stream).buffer);
      length += stream.byteLength;
      append('\nendstream\n');
    }
    append('endobj\n');
  };
  append('%PDF-1.4\n');
  object(1, '<< /Type /Catalog /Pages 2 0 R >>');
  object(2, `<< /Type /Pages /Count ${pages.length} /Kids [${pages.map((_, i) => `${3 + 3 * i} 0 R`).join(' ')}] >>`);
  pages.forEach(({ width, height, data }, index) => {
    if (width <= 0 || height <= 0 || !data || data.length !== Math.ceil(width / 8) * height) throw new Error('打印页数据不完整');
    const id = 3 + 3 * index;
    const [paperW, paperH] = width > height ? [842, 595] : [595, 842];
    const scale = Math.min(paperW / width, paperH / height);
    const w = width * scale;
    const h = height * scale;
    const matrix = [w, 0, 0, h, (paperW - w) / 2, (paperH - h) / 2].map(n => n.toFixed(4)).join(' ');
    const content = encoder.encode(`q\n${matrix} cm\n/Ink Do\nQ\n`);
    object(id, `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${paperW} ${paperH}] /Resources << /XObject << /Ink ${id + 1} 0 R >> >> /Contents ${id + 2} 0 R >>`);
    object(id + 1, `<< /Type /XObject /Subtype /Image /Width ${width} /Height ${height} /ColorSpace /DeviceGray /BitsPerComponent 1 /Decode [1 0] /Length ${data.length} >>`, data);
    object(id + 2, `<< /Length ${content.length} >>`, content);
  });
  const xref = length;
  append(`xref\n0 ${offsets.length}\n0000000000 65535 f \n`);
  for (const offset of offsets.slice(1)) append(`${String(offset).padStart(10, '0')} 00000 n \n`);
  append(`trailer\n<< /Size ${offsets.length} /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`);
  return new Blob(parts, { type: 'application/pdf' });
}
