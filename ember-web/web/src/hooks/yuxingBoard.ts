/** Only the built-in disk with this exact revision has the verified menu and padding. */
export async function withYuxingBoard(original: Uint8Array<ArrayBuffer>): Promise<Uint8Array<ArrayBuffer>> {
  const id = '895647ce5294247d2a70c9824cb649aac86fb1facc430585d2379711dfc831a1';
  if (!globalThis.crypto?.subtle) return original;
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', original));
  if (Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('') !== id) return original;

  // The unimplemented second icon jumps straight back to the menu at $E99D.
  // On the working copy, redirect that one entry to unused space at $FFDA.
  const disk = original.slice();
  disk.set([0x4c, 0xda, 0xff], 0x46ba8);
  disk.set([
    0xa5, 0x20, 0xd0, 0x03, 0x4c, 0xbd, 0xe9, // offline: use the guest's normal login prompt
    0x20, 0xfe, 0xf0,                         // prepare serial output
    0xa9, 0x42, 0x20, 0x18, 0x83, 0xb0, 0xf9, // prefix B to the usual F command
    0x4c, 0x9a, 0xe2,                         // reuse native read/write/reply controls
  ], 0x481da);
  return disk;
}
