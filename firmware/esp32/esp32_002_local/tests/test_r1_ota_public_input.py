#!/usr/bin/env python3
"""Real public key and fail-closed input cases; ephemeral keys are never release inputs."""
import base64
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

APP=Path(__file__).resolve().parents[1]
TOOL=APP/'tools/prepare_r1_ota_policy.py'


def keygen(*args):
    private=subprocess.run(['openssl','genpkey',*args],check=True,capture_output=True,timeout=30).stdout
    public=subprocess.run(['openssl','pkey','-pubout'],input=private,check=True,capture_output=True,timeout=15).stdout
    return private, public


class OtaPublicInputTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.private, cls.public=keygen('-algorithm','RSA','-pkeyopt','rsa_keygen_bits:2048')
        cls.small=keygen('-algorithm','RSA','-pkeyopt','rsa_keygen_bits:1024')[1]
        cls.ec=keygen('-algorithm','EC','-pkeyopt','ec_paramgen_curve:P-256')[1]
        cls.pss=keygen('-algorithm','RSA-PSS','-pkeyopt','rsa_keygen_bits:2048')[1]
        cls.der=base64.b64decode(b''.join(cls.public.splitlines()[1:-1]))
        cls.fp=hashlib.sha256(cls.der).hexdigest()

    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='r1-public-input-fixture-')
        self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name)
        self.key=self.root/'input.pem'
        self.key.write_bytes(self.public)
        self.out=self.root/'policy'

    def call(self, **args):
        flags={'public-key':self.key,'output-directory':self.out,'approved-spki-sha256':self.fp,
               'target':'YN038-V1.1','model':826,'previous-counter':41,'counter':42}
        flags.update(args)
        words=[sys.executable,str(TOOL)]
        for k,v in flags.items(): words.extend(('--'+k,str(v)))
        return subprocess.run(words,capture_output=True,text=True,timeout=20)

    def rejected(self, text, **args):
        r=self.call(**args)
        self.assertEqual(r.returncode,1,(r.stdout,r.stderr))
        self.assertIn(text,r.stderr)
        self.assertFalse(r.stdout)
        self.assertNotIn('-----BEGIN',r.stderr)
        self.assertFalse(self.out.exists())

    def test_positive_approved_spki_and_exact_header_bytes(self):
        r=self.call(**{'approved-spki-sha256':self.fp.upper(),'target':'YN038-??/"\\V1.1'})
        self.assertEqual(r.returncode,0,r.stderr)
        evidence=json.loads((self.out/'policy-preflight.json').read_bytes())
        self.assertEqual(evidence,json.loads(r.stdout))
        self.assertEqual(evidence['spki_sha256'],self.fp)
        self.assertEqual(evidence['rsa_bits'],2048)
        self.assertEqual(evidence['status'],'PUBLIC_INPUT_VALIDATED_NOT_RELEASE_AUTHORIZATION')
        self.assertEqual(evidence['build'],'NOT_RUN')
        self.assertEqual(evidence['field_qualification'],'NOT_RUN')
        header=(self.out/'adh_r1_ota_policy.h').read_bytes()
        self.assertEqual(evidence['header']['sha256'],hashlib.sha256(header).hexdigest())
        self.assertIn(b'OTA_RELEASE_COUNTER 42U',header)
        self.assertIn(b'\\077\\077/',header)
        # The generated C literal compiles to the exact canonical text and to the
        # original SPKI public key. No test private key enters the header.
        c=self.out/'probe.c'; c.write_text('#include "adh_r1_ota_policy.h"\n#include <stdio.h>\n'
                          'int main(void) { puts(OTA_RELEASE_TARGET); fputs(OTA_RELEASE_PUBLIC_KEY_PEM, stdout); }\n',encoding='ascii')
        exe=self.out/'probe'
        subprocess.run(['cc','-std=c11','-Wtrigraphs','-Werror',str(c),'-o',str(exe)],check=True,capture_output=True,timeout=20)
        printed=subprocess.run([str(exe)],check=True,capture_output=True,timeout=5).stdout
        self.assertEqual(printed,b'YN038-??/"\\V1.1\n'+self.public)
        r=self.call()
        self.assertEqual(r.returncode,1)
        self.assertIn('refusing overwrite',r.stderr)
        self.assertEqual((self.out/'adh_r1_ota_policy.h').read_bytes(),header)

    def test_mismatched_or_malformed_approval_digest(self):
        self.rejected('fingerprint differs',**{'approved-spki-sha256':'0'*64})
        self.rejected('independently approved',**{'approved-spki-sha256':'not-approved'})

    def test_private_or_mixed_input_is_never_copied(self):
        for b in (self.private,self.public+self.private,self.public+self.public):
            with self.subTest(length=len(b)):
                self.key.write_bytes(b)
                self.rejected('one PUBLIC KEY PEM only')

    def test_wrong_algorithms_or_too_small_are_rejected(self):
        for key,why in ((self.ec,'only rsaEncryption'),(self.pss,'only rsaEncryption'),(self.small,'2048..4096')):
            self.key.write_bytes(key)
            self.rejected(why)

    def test_bounds_and_rollback(self):
        self.rejected('strictly exceed',counter=41)
        self.rejected('strictly exceed',counter=40)
        self.rejected('strictly exceed',counter=2**32)
        self.rejected('positive uint32',model=0)
        self.rejected('printable ASCII',target='test release')
        self.rejected('printable ASCII',target='x'*48)

    def test_bad_der_and_extra_payload(self):
        bad=base64.b64encode(self.der+b'\x00')
        self.key.write_bytes(b'-----BEGIN PUBLIC KEY-----\n'+bad+b'\n-----END PUBLIC KEY-----\n')
        self.rejected('trailing public-key data')
        self.key.write_bytes(b'x'*8200)
        self.rejected('oversized')

    def test_will_not_write_checkout(self):
        dest=APP/'.fixture-policy-do-not-create'
        self.assertFalse(dest.exists())
        self.rejected('outside the source checkout',**{'output-directory':dest})
        self.assertFalse(dest.exists())


if __name__=='__main__': unittest.main(verbosity=2)
