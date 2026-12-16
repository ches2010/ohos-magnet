export interface MagnetInfo {
  infoHash: string;
  name: string;
  trackers: string[];
}

const BASE32_ALPHABET: string = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';

function base32ToHex(s: string): string {
  let bits: number = 0;
  let value: number = 0;
  let hex: string = '';
  const up: string = s.toUpperCase();
  for (let i = 0; i < up.length; i++) {
    const idx: number = BASE32_ALPHABET.indexOf(up.charAt(i));
    if (idx < 0) {
      throw new Error('E_MAGNET_INVALID');
    }
    value = (value << 5) | idx;
    bits += 5;
    while (bits >= 4) {
      bits -= 4;
      hex += ((value >> bits) & 0x0f).toString(16);
    }
  }
  return hex;
}

export function parseMagnet(uri: string): MagnetInfo {
  const trimmed: string = uri.trim();
  if (!trimmed.startsWith('magnet:?')) {
    throw new Error('E_MAGNET_INVALID');
  }
  const query: string = trimmed.substring('magnet:?'.length);
  const parts: string[] = query.split('&');
  let infoHash: string = '';
  let name: string = '';
  const trackers: string[] = [];
  for (let i = 0; i < parts.length; i++) {
    const p: string = parts[i];
    const eq: number = p.indexOf('=');
    if (eq <= 0) {
      continue;
    }
    const key: string = decodeURIComponent(p.substring(0, eq));
    const val: string = decodeURIComponent(p.substring(eq + 1));
    if (key === 'xt' && val.startsWith('urn:btih:') && infoHash === '') {
      let ih: string = val.substring('urn:btih:'.length);
      if (ih.length === 32) {
        ih = base32ToHex(ih);
      }
      infoHash = ih.toLowerCase();
    } else if (key === 'dn') {
      name = val;
    } else if (key === 'tr') {
      trackers.push(val);
    }
  }
  if (infoHash.length !== 40) {
    throw new Error('E_MAGNET_INVALID');
  }
  return { infoHash: infoHash, name: name, trackers: trackers };
}
