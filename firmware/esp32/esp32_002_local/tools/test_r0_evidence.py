"""Only evidence tooling tests: no firmware, serial, hardware or production endpoint."""
from contextlib import redirect_stdout
import copy
from io import BytesIO, StringIO
import json
import os
from pathlib import Path
import tempfile
import unittest
import warnings
import zipfile

import r0_evidence as e

FIXTURE = '0' * 64
ALT = '1' * 64


def sample_zip(entries):
    b = BytesIO()
    with warnings.catch_warnings(), zipfile.ZipFile(b, 'w') as z:
        warnings.simplefilter('ignore', UserWarning)
        for name, data in entries:
            z.writestr(name, data)
    return b.getvalue()


def sample_spec(b, count):
    return {'size_bytes':len(b),'sha256':e.digest(b),'count':count,'main':(FIXTURE,ALT),
            'frozen':(FIXTURE,ALT),'expected':{},'records':[], 'execution_workpackage':'synthetic-test'}


def observation(test_id='HW-01'):
    return {'workpackage_id':e.WP,'test_id':test_id,'record_id':'DRY-RUN',
            'device':{'alias':'synthetic-never-qualifies'}, 'hardware':{'model':'synthetic'},
            'environment':{'test':'unit'},'preconditions':['synthetic'],'procedure':['synthetic'],
            'firmware':{'commit':FIXTURE,'tree':ALT,'image_sha256':FIXTURE},
            'expected':'unit fixture','actual':'unit fixture','limitations':['no real device'],
            'executor':'unit-test','observed_utc':'2026-12-07T00:00:00Z','result':'PASS',
            'authorization_ref':'synthetic-token-not-an-authorization','attachments':['summary.txt']}


class CustodyTests(unittest.TestCase):
    def test_traversal_and_duplicates(self):
        for bad in ('../log', '/absolute', 'a/../z', 'a//b', 'a/.\\b', 'D:/log', '\x00log', ''):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, 'unsafe'):
                e.path_name(bad)
        raw=sample_zip([('same.log', b'a'), ('SAME.log', b'b')])
        with self.assertRaisesRegex(ValueError, 'duplicate ZIP member'):
            e.inventory('g01',sample_spec(raw,2),raw)

    def test_archive_size_and_hash(self):
        raw=sample_zip([('a.log', b'original')]); spec=sample_spec(raw,1)
        altered=raw[:-1]+bytes([raw[-1]^1])
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            e.inventory('g01',spec,altered)
        with self.assertRaisesRegex(ValueError, 'SHA-256'):
            e.inventory('g01',spec,raw[:-1])

    def test_missing_member_detected(self):
        raw=sample_zip([('a.log', b'original')]); spec=sample_spec(raw,1)
        spec['expected']['missing.log']=(FIXTURE,None)
        with self.assertRaisesRegex(ValueError,'missing indexed'):
            e.inventory('g01',spec,raw)

    def test_recorder_source_and_log_association(self):
        rec={'commit':ALT,'tree':FIXTURE,'started_utc':'2026-12-07T00:00:00Z',
             'finished_utc':'2026-12-07T00:00:01Z','log_sha256':FIXTURE}
        for commit,tree,error in [(ALT,FIXTURE,'wrong recorder source'),(FIXTURE,ALT,'recorder/log mismatch')]:
            rec.update(commit=commit,tree=tree)
            raw=sample_zip([('full/a.json',e.encode(rec)), ('full/a.log',b'log')])
            spec=sample_spec(raw,2); spec['records']=[({},'full/a.json','full/a.log','UNIT')]
            with self.assertRaisesRegex(ValueError,error):
                e.inventory('g01',spec,raw)

    def test_content_duplicates_not_silently_coalesced(self):
        items=[{'sha256':ALT,'evidence_id':'g01:b.log'},{'sha256':ALT,'evidence_id':'r0:a.log'}]
        self.assertEqual(e.duplicate_report(items),[{'sha256':ALT,'evidence_ids':['g01:b.log','r0:a.log']}])
        with self.assertRaisesRegex(ValueError,'duplicate manifest'):
            e.verify_manifest({'schema':e.SCHEMA,'workpackage_id':e.WP,'repository':e.REPO,
                               'members':[items[0],items[0]]}, {}, None)
        with self.assertRaisesRegex(ValueError,'duplicate JSON'):
            e.decode(b'{"sha256":0,"sha256":1}')

    def test_no_overwrite_and_missing_cas(self):
        with tempfile.TemporaryDirectory() as t:
            base=Path(t); path=base/'target'; path.write_bytes(b'old')
            with self.assertRaisesRegex(ValueError, 'will not replace'):
                e.immutable_write(path,b'new')
            self.assertEqual(path.read_bytes(),b'old')
            e.immutable_write(path,b'old')
            with self.assertRaisesRegex(ValueError, 'missing object'):
                e.local_loader(base)(e.key(FIXTURE),1,FIXTURE)
            with self.assertRaisesRegex(ValueError, 'unsafe'):
                e.locate(base,'../other')

    def test_observation_requires_evidence_and_no_implied_applicability(self):
        raw=observation()
        self.assertEqual(e.hardware_record(raw),['summary.txt'])
        raw['attachments']=[]
        with self.assertRaisesRegex(ValueError, 'original evidence'):
            e.hardware_record(raw)
        raw.update(result='NOT_APPLICABLE', applicability_approval_ref=None)
        with self.assertRaisesRegex(ValueError, 'Owner applicability'):
            e.hardware_record(raw)

    def test_incomplete_40_cell_assertion_rejected(self):
        raw=observation('HW-05'); raw['cells']=[]
        with self.assertRaisesRegex(ValueError, '40 unique'):
            e.hardware_record(raw)
        raw['cells']=[{'row':row,'column':col,'result':'PASS','command':'fixture',
                       'controller_ack':'fixture','board_state':'fixture','mechanical_feedback':'fixture',
                       'attachment':'summary.txt'} for row in range(1,11) for col in range(1,5)]
        self.assertEqual(e.hardware_record(raw),['summary.txt'])
        raw['cells'][0]['mechanical_feedback']=''
        with self.assertRaisesRegex(ValueError, 'mechanism'):
            e.hardware_record(raw)

    def test_observation_wrong_binding_rejected(self):
        j=observation(); raw=e.encode(j); attach=b'unit-data'
        r={'record_id':j['record_id'],'test_id':j['test_id'],'firmware':j['firmware'],
           'result_observed':'PASS','record':e.stored_object(raw),
           'attachments':[{'source':'summary.txt',**e.stored_object(attach)}]}
        objects={e.key(e.digest(b)):b for b in (raw,attach)}
        load=lambda p,n,h:e.checked(objects[p],n,h,p)
        e.validate_hardware(r,load)
        changed=copy.deepcopy(r); changed['firmware']['commit']=ALT
        with self.assertRaisesRegex(ValueError, 'association mismatch'):
            e.validate_hardware(changed,load)

    def test_nonloopback_plaintext_blocked_and_loopback_opt_in(self):
        ns=type('Args',(),{'remote':'http://example.invalid','allow_loopback_http':True,'ca_bundle':None})()
        with self.assertRaisesRegex(ValueError,'HTTPS'):
            e.remote_reader(ns)
        ns.remote='http://127.0.0.1:1234'; ns.allow_loopback_http=False
        with self.assertRaisesRegex(ValueError,'explicit loopback'):
            e.remote_reader(ns)
        ns.remote='https://user:password@example.invalid'
        with self.assertRaisesRegex(ValueError,'HTTPS'):
            e.remote_reader(ns)

    def test_failed_run_writes_audit_and_never_publishes(self):
        with tempfile.TemporaryDirectory() as t, redirect_stdout(StringIO()):
            root=Path(t); dest=root/'report.json'
            self.assertEqual(e.main(['verify','--indexes',t,'--store',str(root/'store'),
                                     '--report',str(dest),'--manifest-sha256',FIXTURE]),1)
            self.assertEqual(json.loads(dest.read_bytes())['integrity'],'FAIL')
            self.assertFalse((root/'store').exists())


if __name__ == '__main__':
    unittest.main()
