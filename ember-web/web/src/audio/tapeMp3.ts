const TAPE_SAMPLE_RATE = 32_000;
const MP3_BITRATE_KBPS = 160;
const SAMPLES_PER_FRAME = 1_152;
const ENCODE_SLICE_MS = 8;

/** Encode mono TapeSink PCM. Keep the input stable until the promise resolves. */
export async function encodeTapeMp3(samples: Int16Array, sampleRate: number): Promise<Blob> {
  if (sampleRate !== TAPE_SAMPLE_RATE) {
    throw new RangeError(`Tape MP3 encoding requires ${TAPE_SAMPLE_RATE} Hz PCM`);
  }

  const { Mp3Encoder } = await import('@breezystack/lamejs');
  const encoder = new Mp3Encoder(1, sampleRate, MP3_BITRATE_KBPS);
  const chunks: BlobPart[] = [];
  let sliceStart = performance.now();

  for (let offset = 0; offset < samples.length; offset += SAMPLES_PER_FRAME) {
    if (performance.now() - sliceStart >= ENCODE_SLICE_MS) {
      // Give the browser a chance to paint and handle input during long exports.
      await new Promise<void>((resolve) => setTimeout(resolve, 0));
      sliceStart = performance.now();
    }
    const bytes = encoder.encodeBuffer(samples.subarray(offset, offset + SAMPLES_PER_FRAME));
    if (bytes.length > 0) chunks.push(new Uint8Array(bytes));
  }

  chunks.push(new Uint8Array(encoder.flush()));
  return new Blob(chunks, { type: 'audio/mpeg' });
}
