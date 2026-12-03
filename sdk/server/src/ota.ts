import {
  constants, createHash, createPrivateKey, createPublicKey, KeyObject,
  sign, verify,
} from 'node:crypto';

/** Exact ota_manifest_encode() v1 layout; this SDK publishes ESP32 images only. */
export const OTA_MANIFEST_WIRE_SIZE = 392;
export const OTA_MAX_IMAGE_BYTES = 0x200000;
export interface EspOtaManifestUnsigned {
  readonly kind: 1;
  readonly release_counter: number;
  readonly image_size: number;
  readonly model: number;
  readonly target: string;
  readonly version: string;
  readonly url: string;
  readonly sha256: string;
}
export interface EspOtaManifest extends EspOtaManifestUnsigned {
  readonly signature: string;
}
export type OtaManifest = EspOtaManifest;
export type OtaKey = KeyObject | string | Buffer;
export type OtaReleaseFields = Omit<EspOtaManifestUnsigned, 'kind' | 'image_size' | 'sha256'>;

function u32(value: unknown, name: string, positive = false): asserts value is number {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < (positive ? 1 : 0) || value > 0xffffffff)
    throw new TypeError(`${name} must be ${positive ? 'a positive' : 'an'} unsigned 32-bit integer`);
}
function ascii(value: unknown, capacity: number, name: string): asserts value is string {
  // C arrays include the terminal NUL; every subsequent byte must be zero.
  if (typeof value !== 'string' || !value.length || value.length >= capacity || !/^[\x21-\x7e]+$/.test(value))
    throw new TypeError(`${name} must fit a NUL-terminated ${capacity}-byte printable ASCII field`);
}
function unsigned(value: EspOtaManifestUnsigned): void {
  if (!value || value.kind !== 1) throw new TypeError('only existing ESP32 OTA kind=1 is supported');
  u32(value.release_counter, 'release_counter', true);
  u32(value.image_size, 'image_size', true);
  u32(value.model, 'model');
  ascii(value.target, 48, 'target');
  ascii(value.version, 32, 'version');
  ascii(value.url, 256, 'url');
  if (!value.url.startsWith('https://') || value.url.length === 8 || /[@#\\]/.test(value.url))
    throw new TypeError('url must satisfy the firmware canonical HTTPS URL contract');
  if (typeof value.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(value.sha256))
    throw new TypeError('sha256 must be exactly 32 bytes of lowercase hex');
}

/** No JSON, native struct padding, signature bytes or host endianness are signed. */
export function encodeManifest(manifest: EspOtaManifestUnsigned): Buffer {
  unsigned(manifest);
  const result = Buffer.alloc(OTA_MANIFEST_WIRE_SIZE); // NUL padding is signed.
  Buffer.from('ADHUPD1\0', 'ascii').copy(result, 0);
  result.writeUInt32BE(manifest.kind, 8);
  result.writeUInt32BE(manifest.release_counter, 12);
  result.writeUInt32BE(manifest.image_size, 16);
  result.writeUInt32BE(manifest.model, 20);
  result.write(manifest.target, 24, 'ascii');
  result.write(manifest.version, 72, 'ascii');
  result.write(manifest.url, 104, 'ascii');
  Buffer.from(manifest.sha256, 'hex').copy(result, 360);
  return result;
}

function rsa(key: KeyObject): void {
  const bits = key.asymmetricKeyDetails?.modulusLength;
  // Firmware accepts RSA, not EC or RSA-PSS-only keys; signature storage is 512 B.
  if (key.asymmetricKeyType !== 'rsa' || !bits || bits < 2048 || bits > 4096)
    throw new TypeError('firmware release keys must be RSA 2048..4096 bits');
}
function privateKey(input: OtaKey): KeyObject {
  const key = input instanceof KeyObject ? input : createPrivateKey(input);
  if (key.type !== 'private') throw new TypeError('a private signing key is required');
  rsa(key);
  return key;
}
function publicKey(input: OtaKey): KeyObject {
  const key = input instanceof KeyObject && input.type === 'public' ? input : createPublicKey(input);
  rsa(key);
  return key;
}

/** Key material must be injected by the host application; nothing is read or logged. */
export function signManifest(manifest: EspOtaManifestUnsigned, key: OtaKey): EspOtaManifest {
  const canonical = encodeManifest(manifest);
  const signature = sign('sha256', canonical, { key: privateKey(key), padding: constants.RSA_PKCS1_PADDING });
  // Explicit fields ensure unrelated properties cannot accidentally become wire data.
  return Object.freeze({
    kind: 1, release_counter: manifest.release_counter, image_size: manifest.image_size,
    model: manifest.model, target: manifest.target, version: manifest.version,
    url: manifest.url, sha256: manifest.sha256, signature: signature.toString('hex'),
  });
}

/** Parses the actual manifest object, not its {schema,available,manifest} envelope. */
export function parseEspOtaManifest(value: unknown): EspOtaManifest {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new TypeError('manifest must be an object');
  const record = value as Record<string, unknown>;
  const fields = ['kind', 'release_counter', 'image_size', 'model', 'target', 'version', 'url', 'sha256', 'signature'];
  if (Object.keys(record).length !== fields.length || fields.some(name => !Object.hasOwn(record, name)))
    throw new TypeError('manifest fields must match the ESP32 v1 contract');
  const candidate = record as unknown as EspOtaManifest;
  unsigned(candidate);
  if (typeof candidate.signature !== 'string' || candidate.signature.length < 512 ||
      candidate.signature.length > 1024 || !/^(?:[0-9a-f]{2})+$/.test(candidate.signature))
    throw new TypeError('signature must be 256..512 bytes of lowercase hex');
  return Object.freeze({
    kind: 1, release_counter: candidate.release_counter, image_size: candidate.image_size,
    model: candidate.model, target: candidate.target, version: candidate.version,
    url: candidate.url, sha256: candidate.sha256, signature: candidate.signature,
  });
}

export function verifyManifest(manifest: EspOtaManifest, key: OtaKey): boolean {
  try {
    const parsed = parseEspOtaManifest(manifest);
    return verify('sha256', encodeManifest(parsed), { key: publicKey(key), padding: constants.RSA_PKCS1_PADDING },
      Buffer.from(parsed.signature, 'hex'));
  } catch {
    // Invalid input/key/signature is an explicit false verdict, never an unsigned fallback.
    return false;
  }
}

/** Mirrors the client's literal origin boundary check; URL normalization cannot weaken it. */
export function assertSameOriginImageUrl(url: string, origin: string): void {
  if (!/^https:\/\/[A-Za-z0-9.-]+$/.test(origin)) throw new TypeError('origin must be the configured HTTPS DNS authority without port/path');
  ascii(url, 256, 'url');
  if (!url.startsWith(origin + '/') || /[@#\\]/.test(url) || new URL(url).origin !== new URL(origin).origin)
    throw new TypeError('image URL must use the exact configured HTTPS origin and a path');
}

/** Build from the exact image bytes, not a separately claimed digest/length. */
export function createSignedManifest(fields: OtaReleaseFields, image: Uint8Array, key: OtaKey): EspOtaManifest {
  if (!(image instanceof Uint8Array) || !image.byteLength || image.byteLength > OTA_MAX_IMAGE_BYTES)
    throw new TypeError('ESP32 image must fit the current 2 MiB OTA slot');
  return signManifest({ ...fields, kind: 1, image_size: image.byteLength,
    sha256: createHash('sha256').update(image).digest('hex') }, key);
}
