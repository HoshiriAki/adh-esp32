#!/usr/bin/env python3
"""Validate approved public inputs and prepare an external R1 OTA policy header.

This tool neither generates release keys nor signs/builds/deploys an image.
"""
import argparse
import base64
import binascii
from datetime import datetime, timezone
import hashlib
import hmac
import json
from pathlib import Path
import re
import subprocess
import sys
import textwrap

ROOT = Path(__file__).resolve().parents[4]
MAX_INPUT = 8192
MAX_U32 = (1 << 32) - 1
# rsaEncryption (not RSASSA-PSS) with the standard explicit NULL parameters.
RSA_ALG = bytes.fromhex('06092a864886f70d0101010500')


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def tlv(data, expected):
    require(len(data) >= 2 and data[0] == expected, 'invalid public-key DER structure')
    length = data[1]
    offset = 2
    if length >= 128:
        count = length & 127
        require(1 <= count <= 2 and len(data) >= 2+count and data[2], 'invalid public-key DER length')
        length = int.from_bytes(data[2:2+count], 'big')
        require(length >= 128, 'non-canonical public-key DER length')
        offset += count
    require(offset+length <= len(data), 'truncated public-key DER structure')
    return data[offset:offset+length], data[offset+length:]


def integer(data):
    value, rest = tlv(data, 2)
    require(value and value[0] < 128 and (len(value) == 1 or value[0] or value[1] >= 128),
            'invalid public-key integer encoding')
    return int.from_bytes(value, 'big'), rest


def rsa_size(der):
    spki, rest = tlv(der, 48)
    require(not rest, 'trailing public-key data')
    alg, values = tlv(spki, 48)
    require(alg == RSA_ALG, 'only rsaEncryption SPKI with explicit NULL is accepted')
    bits, rest = tlv(values, 3)
    require(not rest and bits and bits[0] == 0, 'invalid SPKI bit string')
    body, rest = tlv(bits[1:], 48)
    require(not rest, 'trailing RSA public-key data')
    modulus, body = integer(body)
    exponent, rest = integer(body)
    require(not rest and modulus % 2 and 3 <= exponent <= MAX_U32 and exponent % 2,
            'invalid RSA public parameters')
    size = modulus.bit_length()
    require(2048 <= size <= 4096, 'RSA key must fit the firmware 2048..4096-bit signature limits')
    return size


def public_key(path):
    with path.open('rb') as f:
        raw = f.read(MAX_INPUT+1)
    require(0 < len(raw) <= MAX_INPUT, 'missing or oversized public-key file')
    # Check before decoding or sending any input to OpenSSL. No input data is
    # printed; private material is never copied to an output or build context.
    raw = raw.replace(b'\r\n', b'\n')
    pattern = rb'-----BEGIN PUBLIC KEY-----\n([A-Za-z0-9+/=\n]+)\n-----END PUBLIC KEY-----\n?'
    pem = re.fullmatch(pattern, raw)
    require(pem is not None, 'one PUBLIC KEY PEM only; no private key, certificate or extra material')
    try:
        der = base64.b64decode(pem[1].replace(b'\n', b''), validate=True)
    except binascii.Error:
        raise ValueError('invalid public-key PEM encoding') from None
    size = rsa_size(der)
    check = subprocess.run(['openssl','pkey','-pubin','-inform','DER','-pubcheck','-noout'],
                           input=der,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=15)
    require(check.returncode == 0, 'OpenSSL rejected the RSA public key')
    lines = textwrap.wrap(base64.b64encode(der).decode('ascii'),64)
    normalized = '\n'.join(['-----BEGIN PUBLIC KEY-----',*lines,'-----END PUBLIC KEY-----',''])
    return der, size, normalized


def literal(text):
    # Avoid C trigraph expansion in valid printable target strings.
    return json.dumps(text,ensure_ascii=True).replace('?', r'\077')


def prepare(args):
    target=args.target
    require(re.fullmatch(r'[!-~]{1,47}',target), 'target must use 1..47 printable ASCII bytes, no spaces')
    require(1 <= args.model <= MAX_U32, 'model must be a positive uint32')
    require(0 <= args.previous_counter < args.counter <= MAX_U32, 'counter must strictly exceed the approved prior counter')
    require(re.fullmatch(r'[a-fA-F0-9]{64}',args.approved_spki_sha256), 'an independently approved SHA-256 DER fingerprint is required')
    out=args.output_directory.resolve()
    require(not out.is_relative_to(ROOT), 'policy output must be outside the source checkout')
    require(not out.exists(), 'output directory exists; refusing overwrite')
    require(out.parent.is_dir(), 'create the external output parent first')
    der,bits,pem=public_key(args.public_key)
    fingerprint=hashlib.sha256(der).hexdigest()
    require(hmac.compare_digest(fingerprint,args.approved_spki_sha256.lower()), 'public-key fingerprint differs from approved SPKI digest')
    header=('#pragma once\n#define OTA_RELEASE_TARGET '+literal(target)+'\n'
            f'#define OTA_RELEASE_MODEL {args.model}U\n#define OTA_RELEASE_COUNTER {args.counter}U\n'
            '#define OTA_RELEASE_PUBLIC_KEY_PEM '+literal(pem)+'\n').encode('ascii')
    record={'schema':'adh.r1.ota-public-input-preflight.v1','workpackage_id':'ADH-R1-20261207',
            'checked_utc':datetime.now(timezone.utc).isoformat(),'status':'PUBLIC_INPUT_VALIDATED_NOT_RELEASE_AUTHORIZATION',
            'target':target,'model':args.model,'counter':args.counter,'supplied_prior_counter':args.previous_counter,
            'key_algorithm':'RSA','rsa_bits':bits,'spki_sha256':fingerprint,
            'header':{'file':'adh_r1_ota_policy.h','size_bytes':len(header),'sha256':hashlib.sha256(header).hexdigest()},
            'build':'NOT_RUN','field_qualification':'NOT_RUN'}
    # After successful validation only, create a new directory and both files.
    # If I/O fails midway, this incomplete directory must never be reused.
    out.mkdir(exist_ok=False)
    with (out/'adh_r1_ota_policy.h').open('xb') as f:
        f.write(header)
    with (out/'policy-preflight.json').open('x',encoding='utf-8',newline='\n') as f:
        f.write(json.dumps(record,indent=2)+'\n')
    return record


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--public-key',type=Path,required=True,help='approved RSA SPKI PUBLIC KEY PEM; never private key')
    p.add_argument('--approved-spki-sha256',required=True,help='independently provided SHA-256 of canonical SPKI DER')
    p.add_argument('--target',required=True,help='exact release target identifier from the owner')
    p.add_argument('--model',type=int,required=True,help='positive uint32 model')
    p.add_argument('--counter',type=int,required=True,help='new release counter (uint32)')
    p.add_argument('--previous-counter',type=int,required=True,help='approved release floor; 0 only for an approved first release')
    p.add_argument('--output-directory',type=Path,required=True,help='new directory outside checkout')
    try:
        r=prepare(p.parse_args())
    except ValueError as error:
        print(str(error),file=sys.stderr)
        return 1
    except (OSError,subprocess.SubprocessError):
        print('public-input preflight I/O or OpenSSL execution failed',file=sys.stderr)
        return 1
    print(json.dumps(r,ensure_ascii=True))
    return 0


if __name__=='__main__': sys.exit(main())
