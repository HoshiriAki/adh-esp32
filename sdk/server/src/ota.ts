import { createHash } from 'node:crypto';
import { decodeJson } from './protocol.js';

/** Exact ota_manifest_encode() v1 layout; used for deterministic comparison only. */
export const OTA_MANIFEST_WIRE_SIZE = 392;
export const OTA_MAX_IMAGE_BYTES = 0x200000;
export interface EspOtaManifest {
  readonly kind: 1;
  readonly release_counter: number;
  readonly image_size: number;
  readonly model: number;
  readonly target: string;
  readonly version: string;
  readonly url: string;
  readonly sha256: string;
}
export type OtaManifest = EspOtaManifest;
export type OtaReleaseFields = Omit<EspOtaManifest, 'kind' | 'image_size' | 'sha256'>;

const releaseFields = ['release_counter', 'model', 'target', 'version', 'url'] as const;
const manifestFields = ['kind', 'release_counter', 'image_size', 'model', 'target', 'version', 'url', 'sha256'] as const;
function isHttpsDnsOrigin(origin: string): boolean {
  if (!origin.startsWith('https://') || origin.length >= 128) return false;
  const dns = origin.slice(8);
  return /[A-Za-z-]/.test(dns) && dns.split('.').every(label =>
    label.length > 0 && label.length <= 63 && !/[^A-Za-z0-9-]/.test(label) &&
    !label.startsWith('-') && !label.endsWith('-'));
}

function positiveU32(value: unknown, name: string, max = 0xffffffff): asserts value is number {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < 1 || value > max)
    throw new TypeError(`${name} must be a positive integer no greater than ${max}`);
}
function ascii(value: unknown, capacity: number, name: string): asserts value is string {
  // The capacity includes a terminal NUL.
  if (typeof value !== 'string' || !value.length || value.length >= capacity || /[^\x21-\x7e]/.test(value))
    throw new TypeError(`${name} must fit a NUL-terminated ${capacity}-byte printable ASCII field`);
}
function exactObject(value: unknown, fields: readonly string[]): Record<string, unknown> {
  if (!value || typeof value !== 'object' || Array.isArray(value) ||
      Reflect.ownKeys(value).length !== fields.length || fields.some(name => !Object.hasOwn(value, name)))
    throw new TypeError('fields must match the ESP32 OTA v1 contract');
  return value as Record<string, unknown>;
}

/** Parses the actual manifest object, not its {schema,available,manifest} envelope. */
export function parseEspOtaManifest(value: unknown): EspOtaManifest {
  const { kind, release_counter, image_size, model, target, version, url, sha256 } = exactObject(value, manifestFields);
  if (kind !== 1) throw new TypeError('only ESP32 OTA kind=1 is supported');
  positiveU32(release_counter, 'release_counter');
  positiveU32(image_size, 'image_size', OTA_MAX_IMAGE_BYTES);
  positiveU32(model, 'model');
  ascii(target, 48, 'target');
  ascii(version, 32, 'version');
  ascii(url, 256, 'url');
  const pathStart = url.indexOf('/', 8);
  if (pathStart < 0 || !isHttpsDnsOrigin(url.slice(0, pathStart)) || url[pathStart + 1] === '/' || /[@#\\]/.test(url))
    throw new TypeError('url must satisfy the firmware HTTPS URL contract');
  if (typeof sha256 !== 'string' || sha256.length !== 64 || /[^0-9a-f]/.test(sha256))
    throw new TypeError('sha256 must be exactly 32 bytes of lowercase hex');
  return Object.freeze({ kind, release_counter, image_size, model, target, version, url, sha256 });
}

/** Bounded JSON entry point; rejects duplicate decoded keys before object validation. */
export function decodeEspOtaManifest(raw: Uint8Array): EspOtaManifest {
  if (raw.byteLength > 3072 || (raw[0] === 239 && raw[1] === 187 && raw[2] === 191))
    throw new TypeError('invalid OTA manifest JSON');
  return parseEspOtaManifest(decodeJson(raw));
}

/** Fixed layout, with zero padding. These bytes are not used for authentication. */
export function encodeManifest(value: EspOtaManifest): Buffer {
  const manifest = parseEspOtaManifest(value);
  const result = Buffer.alloc(OTA_MANIFEST_WIRE_SIZE);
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

/** Mirrors the client's literal origin boundary check; URL normalization cannot weaken it. */
export function assertSameOriginImageUrl(url: string, origin: string): void {
  if (!isHttpsDnsOrigin(origin)) throw new TypeError('origin must be the configured HTTPS DNS authority without port/path');
  ascii(url, 256, 'url');
  if (!url.startsWith(origin + '/') || url[origin.length + 1] === '/' || /[@#\\]/.test(url) || new URL(url).origin !== new URL(origin).origin)
    throw new TypeError('image URL must use the exact configured HTTPS origin and a path');
}

/** Take a bounded snapshot before using a caller-owned image. */
export function copyOtaImage(image: Uint8Array): Buffer {
  if (!(image instanceof Uint8Array) || !image.byteLength || image.byteLength > OTA_MAX_IMAGE_BYTES)
    throw new TypeError('ESP32 image must fit the current 2 MiB OTA slot');
  return Buffer.from(image);
}

/** Build from the exact image bytes, not a separately claimed digest/length. */
export function createManifest(fields: OtaReleaseFields, image: Uint8Array): EspOtaManifest {
  const bytes = copyOtaImage(image);
  const { release_counter, model, target, version, url } = exactObject(fields, releaseFields);
  return parseEspOtaManifest({ kind: 1, release_counter, image_size: bytes.length,
    model, target, version, url, sha256: createHash('sha256').update(bytes).digest('hex') });
}

/** Validate trusted host provisioning, independently of a manifest. */
export function validateOtaBoard(target: string, model: number): void {
  ascii(target, 48, 'target');
  positiveU32(model, 'model');
}
