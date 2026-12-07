import { DEVICE_LINK_PATH, linkPrincipal, type DeviceLinkIdentity } from './link-wire.js';
import { assertSameOriginImageUrl, copyOtaImage, createManifest, encodeManifest,
  parseEspOtaManifest, validateOtaBoard, type EspOtaManifest, type OtaReleaseFields } from './ota.js';

export interface DeviceOtaBinding {
  /** The exact principal provisioned for WSS proof and HTTPS Bearer authentication. */
  readonly principal: Readonly<DeviceLinkIdentity>;
  readonly target: string;
  readonly model: number;
}
interface Release {
  readonly manifest: EspOtaManifest;
  readonly bytes: Buffer;
  readonly principals: Set<string>;
}
const principalKey = (p: DeviceLinkIdentity): string => JSON.stringify([p.siteId,p.deviceId,p.model,p.hwRev]);

/** Only a single literal, non-aliased artifact path is registered or served. */
export function isDeviceImagePath(path: string): boolean {
  return /^\/[A-Za-z0-9._~/-]+(?![\s\S])/.test(path) &&
    path.slice(1).split('/').every(segment => segment && segment !== '.' && segment !== '..') &&
    path !== DEVICE_LINK_PATH && !path.startsWith('/api/device/v1/') && !path.startsWith('/api/lockers/gateway/');
}

/**
 * Trusted host-local R1 catalog. Neither WSS frames nor HTTP requests can write here.
 * Share the same instance between the control and image planes. Bindings are copied
 * at construction; registration takes a byte snapshot and never replaces a URL.
 */
export class DeviceOtaCatalog {
  readonly #origin: string;
  readonly #boards = new Map<string, Readonly<Pick<DeviceOtaBinding, 'target' | 'model'>>>();
  readonly #paths = new Map<string, Release>();

  constructor(origin: string, bindings: readonly DeviceOtaBinding[]) {
    assertSameOriginImageUrl(origin + '/firmware.bin', origin);
    this.#origin = origin;
    for (const { principal, target, model } of bindings) {
      linkPrincipal(principal);
      validateOtaBoard(target, model);
      const key = principalKey(principal);
      if (this.#boards.has(key)) throw new TypeError('duplicate OTA board binding');
      this.#boards.set(key, { target, model });
    }
  }

  get origin(): string { return this.#origin; }

  #path(url: string): string {
    assertSameOriginImageUrl(url, this.#origin);
    const path = url.slice(this.#origin.length);
    if (!isDeviceImagePath(path)) throw new TypeError('image URL must have an exact artifact path');
    return path;
  }

  /** Register host-selected release bytes for a provisioned, compatible principal. */
  register(principal: DeviceLinkIdentity, fields: OtaReleaseFields, image: Uint8Array): EspOtaManifest {
    linkPrincipal(principal);
    const key = principalKey(principal);
    const board = this.#boards.get(key);
    if (!board) throw new TypeError('OTA board binding absent');
    const bytes = copyOtaImage(image);
    const manifest = createManifest(fields, bytes);
    if (manifest.target !== board.target || manifest.model !== board.model)
      throw new TypeError('OTA board binding mismatch');
    const path = this.#path(manifest.url);
    const old = this.#paths.get(path);
    if (old) {
      if (!encodeManifest(old.manifest).equals(encodeManifest(manifest)) || !old.bytes.equals(bytes))
        throw new TypeError('OTA image path is immutable');
      old.principals.add(key);
      return old.manifest;
    }
    this.#paths.set(path, { manifest, bytes, principals: new Set([key]) });
    return manifest;
  }

  /** Check all fields against the immutable entry for this WSS principal. */
  forAnnouncement(principal: DeviceLinkIdentity, value: EspOtaManifest): EspOtaManifest | null {
    linkPrincipal(principal);
    const manifest = parseEspOtaManifest(value);
    const release = this.#paths.get(this.#path(manifest.url));
    return release?.principals.has(principalKey(principal)) &&
      encodeManifest(release.manifest).equals(encodeManifest(manifest)) ? release.manifest : null;
  }

  /** Return a copy so even a direct SDK caller cannot mutate bytes under a registered URL. */
  image(principal: DeviceLinkIdentity, path: string): { bytes: Uint8Array; manifest: EspOtaManifest } | null {
    linkPrincipal(principal);
    const release = this.#paths.get(path);
    return release?.principals.has(principalKey(principal)) ?
      { bytes: Buffer.from(release.bytes), manifest: release.manifest } : null;
  }
}
