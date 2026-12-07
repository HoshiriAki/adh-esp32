#!/usr/bin/env python3
"""ADH R0 custody: pin existing evidence, append observations, verify/fetch without executing it."""
import argparse
import collections
import datetime as dt
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import ssl
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
import zipfile

WP = 'ADH-R0-CLOSEOUT-20261207'
REPO = 'HoshiriAki/adh-esp32'
SCHEMA = 'adh.r0.custody.v1'
TEST_IDS = frozenset(f'HW-{i:02}' for i in range(1, 18))
MAX_OBJECT = 256 * 1024 * 1024
MAX_CONTROL = 2 * 1024 * 1024
MAX_MEMBERS = 512
# Frozen public indexes were also byte-verified at the G0.1 archive-sync commit.
PINS = {
    'r0': ('R0_EVIDENCE.json', '04281f64394419bc1e75c6122ada03c1a04f92cf3c727f9692e15fbb73dc5ab7', 60),
    'g01': ('G0_1_HOST_REGRESSION_EVIDENCE.json', '62ba9865e80f18734f7117a9b6cc7e79be1bdf7e53b476558253c807941e9478', 82),
}
HEX = re.compile(r'[0-9a-f]{64}\Z')


def require(ok, message):
    if not ok:
        raise ValueError(message)


def utc_now():
    return dt.datetime.now(dt.timezone.utc).isoformat()


def valid_utc(value):
    try:
        return dt.datetime.fromisoformat(value.replace('Z', '+00:00')).utcoffset() == dt.timedelta(0)
    except (TypeError, AttributeError, ValueError):
        return False


def digest(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return (json.dumps(value, ensure_ascii=False, sort_keys=True, indent=2) + '\n').encode('utf-8')


def no_duplicate_keys(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, 'duplicate JSON key')
        result[key] = value
    return result


def decode(data):
    return json.loads(data.decode('utf-8-sig'), object_pairs_hook=no_duplicate_keys,
                      parse_constant=lambda _: fail('non-finite JSON number'))


def fail(message):
    raise ValueError(message)


def path_name(value):
    require(isinstance(value, str) and re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_./-]*', value), 'unsafe source path')
    p = PurePosixPath(value)
    require(p.as_posix() == value and not p.is_absolute() and '..' not in p.parts, 'unsafe source path')
    return value


def hex_id(value):
    require(isinstance(value, str) and HEX.fullmatch(value), 'invalid digest or Git identity')
    return value


def size_limit(value, maximum=MAX_OBJECT):
    require(type(value) is int and 0 <= value <= maximum, 'invalid evidence size')
    return value


def limited(stream, maximum):
    # Read at most one byte beyond the limit to detect trailing data.
    data = stream.read(maximum + 1)
    require(len(data) <= maximum, 'evidence exceeds limit')
    return data


def read_file(path, maximum=MAX_CONTROL):
    with path.open('rb') as f:
        return limited(f, maximum)


def checked(data, size, sha, label):
    require(len(data) == size and digest(data) == sha, f'byte size/SHA-256 mismatch: {label}')
    return data


def immutable_write(p, b):
    """Publish in one local step without replacing an existing path."""
    p.parent.mkdir(parents=True, exist_ok=True)
    if p.exists():
        require(read_file(p, len(b)) == b, f'will not replace existing different bytes: {p.name}')
        return
    with tempfile.TemporaryDirectory(prefix='.r0-stage-', dir=p.parent) as tmp:
        stage = Path(tmp)/'bytes'
        with stage.open('xb') as f:
            f.write(b)
            f.flush()
            os.fsync(f.fileno())
        try:
            os.link(stage, p)
        except FileExistsError:
            require(read_file(p, len(b)) == b, f'concurrent object differs: {p.name}')


def key(sha):
    sha = hex_id(sha)
    return f'objects/sha256/{sha[:2]}/{sha}'


def manifest_key(sha):
    return f'manifests/sha256/{hex_id(sha)}.json'


def subject(record):
    return (hex_id(record['commit']), hex_id(record['tree']))


def archive_specs(indexes):
    specs = {}
    for group, (filename, pin, count) in PINS.items():
        raw = read_file(indexes/filename)
        require(digest(raw) == pin, f'frozen public index differs: {filename}')
        j = decode(raw)
        expected = {}
        records = []
        if group == 'r0':
            main = subject(j['execution_subject'])
            frozen = main
            env = j['environment']
            ar = j['archive']
            records = [({'commit': main[0], 'tree': main[1]}, 'host.json', 'host.log', 'HOST-PRECHECK'),
                       (j['host'], 'host-runner.json', 'host-runner.log', 'HOST-ALL'),
                       ({**j['field_build'], 'result': {'BUILD_PASS':'PASS'}[j['field_build']['result']]},
                        'field.json', 'field.log', 'FIELD')]
            for x in j['logs'].values():
                expected[x['name']] = (x['sha256'], None)
            for x in j['host']['commands']:
                log = x['raw_log']
                expected[log['name']] = (log['sha256'], None)
            for x in j['field_build']['artifacts']:
                expected[x['file']] = (x['sha256'], x['bytes'])
        else:
            main = subject(j['verified_source']); frozen = subject(j['frozen_parent'])
            env = j['environment']; ar = j['availability']['zip']
            for r in (j['reproduction'] + j['targeted_retest'] + [j['host_full'],
                      j['mutation']['negative_controls'], j['field_build']]):
                records.append((r, r['recorder']['path'], r['log']['path'], r['id']))
                for x in (r['recorder'], r['log']):
                    expected[x['path']] = (x['sha256'], x['bytes'])
            for x in j['logs'] + j['nested_helper_records'] + j['field_build']['artifacts']:
                expected[x['path']] = (x['sha256'], x['bytes'])
        specs[group] = {'index': filename, 'index_sha256': pin, 'execution_workpackage': j['package_id'],
                        'archive_filename': path_name(ar.get('path', ar.get('name'))),
                        'size_bytes': size_limit(ar['bytes']), 'sha256': hex_id(ar['sha256']),
                        'count': count, 'main': main, 'frozen': frozen, 'environment': env,
                        'expected': expected, 'records': records}
    return specs


def default_test(path):
    if m := re.search(r'(?:^|/)(host-\d\d)\.', path, re.I):
        return m.group(1).upper()
    if 'wifi-linearization' in path:
        return 'HOST-25'
    if 'ethernet-session' in path:
        return 'HOST-24'
    if path.startswith(('field/', 'artifacts/', 'build-metadata/', 'effective-sdkconfig')):
        return 'FIELD'
    return 'PROVENANCE'


def inventory(group, spec, data):
    checked(data, spec['size_bytes'], spec['sha256'], group)
    from io import BytesIO
    with zipfile.ZipFile(BytesIO(data)) as z:
        infos = z.infolist()
        require(len(infos) == spec['count'] <= MAX_MEMBERS, 'unexpected archive entry count')
        require(sum(i.file_size for i in infos) <= MAX_OBJECT, 'archive exceeds expansion limit')
        members, names = {}, set()
        for i in infos:
            name = path_name(i.filename)
            require(name.casefold() not in names, 'duplicate ZIP member')
            names.add(name.casefold())
            require(not i.is_dir() and (i.external_attr >> 16) & 0o170000 in (0, 0o100000)
                    and not i.flag_bits & 1, 'unsupported ZIP member')
            with z.open(i) as stream:
                members[name] = limited(stream, i.file_size)
            require(len(members[name]) == i.file_size, 'ZIP member size mismatch')
    for name, (sha, size) in spec['expected'].items():
        require(name in members, f'missing indexed ZIP member: {name}')
        b = members[name]
        checked(b, len(b) if size is None else size, sha, name)
    exact = {}
    grouped = {}
    for reference, record_file, log_file, test in spec['records']:
        rec = decode(members[record_file])
        default = spec['frozen'] if record_file.startswith('before/') else spec['main']
        require(subject(rec) == default, f'wrong recorder source binding: {record_file}')
        if 'commit' in reference:
            require(subject(reference) == default, f'wrong index source binding: {record_file}')
        for k in ('started_utc', 'finished_utc', 'exit_code', 'result'):
            if k in reference:
                require(rec[k] == reference[k], f'recorder/index mismatch: {record_file} {k}')
        require(valid_utc(rec['started_utc']) and valid_utc(rec['finished_utc']), 'invalid recorder timestamp')
        require(digest(members[log_file]) == rec['log_sha256'], f'recorder/log mismatch: {log_file}')
        for f in {record_file, log_file, record_file.removesuffix('.json')+'-recorder.log'}:
            if f in members:
                exact[f] = (test, rec['finished_utc'])
        if group == 'g01':
            grouped.setdefault(record_file.split('/')[0], []).append(rec['finished_utc'])
    if group == 'g01':
        require(subject(decode(members['candidate.json'])) == spec['main'], 'wrong candidate binding')
        fr = decode(members['freeze.json'])
        require((fr['head'], fr['tree']) == spec['frozen'], 'wrong freeze binding')
    else:
        for path in ('baseline.json','summary.json','source-snapshot-proof.json'):
            require(subject(decode(members[path])) == spec['main'], f'wrong R0 source binding: {path}')
    items = []
    for name, b in sorted(members.items()):
        parts = name.split('/')
        phase = parts[1] if parts[0] == 'nested' else parts[0]
        commit, tree = spec['frozen'] if phase == 'before' or name == 'freeze.json' else spec['main']
        test, time = exact.get(name, (default_test(name), None))
        if group == 'r0' and test.startswith('HOST-') and time is None:
            # Sliced logs have the runner observation anchor, not an independently recorded time.
            reference_time = exact['host-runner.log'][1]
        elif group == 'r0' and test == 'FIELD' and time is None:
            reference_time = exact['field.log'][1]
        else:
            reference_time = max(grouped.get('field' if test == 'FIELD' else phase, []), default=None)
        category = ('build-artifact' if name.startswith('artifacts/') else 'build-evidence' if test == 'FIELD'
                    else 'mutation-evidence' if test in ('HOST-15','MUTATION-FAILURE-REPORTING')
                    else 'host-evidence' if test.startswith('HOST-') else 'execution-provenance')
        items.append({'evidence_id': group+':'+name, 'source':name, 'repository':REPO, 'workpackage_id':WP,
                      'execution_workpackage':spec['execution_workpackage'], 'commit':commit, 'tree':tree,
                      'archive_id':group, 'test_id':test, 'category':category,
                      'created_at_utc':time, 'reference_time_utc':None if time else reference_time,
                      'time_basis':'recorder_finished_utc' if time else 'not_recorded_for_member',
                      'environment_ref':group+':environment', 'executor':'local engineering agent (original indexed producer)',
                      'size_bytes':len(b), 'sha256':digest(b), 'sensitivity':'OWNER_RESTRICTED',
                      'availability':'OWNER_LOCAL_CUSTODY', 'storage_key':key(spec['sha256']),
                      'verification':'checked_against_pinned_archive'})
    return items


def archive_rows(specs, loader):
    archives, items = [], []
    for group, spec in specs.items():
        data = loader(key(spec['sha256']), spec['size_bytes'], spec['sha256'])
        items += inventory(group, spec, data)
        archives.append({'archive_id':group, 'commit':spec['main'][0], 'tree':spec['main'][1],
                         'execution_workpackage':spec['execution_workpackage'], 'repository':REPO,
                         'workpackage_id':WP, 'index':spec['index'], 'index_sha256':spec['index_sha256'],
                         'source':spec['archive_filename'], 'members':spec['count'],
                         'storage_key':key(spec['sha256']), 'size_bytes':spec['size_bytes'], 'sha256':spec['sha256'],
                         'environment':spec['environment'], 'sensitivity':'OWNER_RESTRICTED',
                         'availability':'OWNER_LOCAL_CUSTODY', 'storage_uri':None})
    return archives, items


def duplicate_report(items):
    copies = collections.defaultdict(list)
    for i in items:
        copies[i['sha256']].append(i['evidence_id'])
    return [{'sha256':s,'evidence_ids':sorted(ids)} for s,ids in sorted(copies.items()) if len(ids)>1]


def hardware_record(j):
    require(j['workpackage_id'] == WP and j['test_id'] in TEST_IDS, 'invalid hardware work package/test ID')
    require(j['result'] in ('PASS','FAIL','UNKNOWN','NOT_RUN','NOT_APPLICABLE'), 'invalid observation state')
    require(re.fullmatch(r'[A-Za-z0-9_-]{1,64}', j['record_id']), 'invalid hardware record ID')
    hex_id(j['firmware']['commit']); hex_id(j['firmware']['tree']); hex_id(j['firmware']['image_sha256'])
    require(valid_utc(j['observed_utc']) and bool(j['executor']), 'hardware observation needs UTC and executor')
    for k in ('device','hardware','environment','preconditions','procedure','expected','actual','limitations'):
        require(bool(j[k]), f'hardware record missing {k}')
    if j['result'] in ('PASS','FAIL'):
        require(bool(j['authorization_ref']) and bool(j['attachments']), 'observation needs authorization reference and original evidence')
    if j['result'] == 'NOT_APPLICABLE':
        require(bool(j['applicability_approval_ref']), 'missing Owner applicability decision')
    require(isinstance(j['attachments'], list), 'attachments must be an array')
    names = [path_name(x) for x in j['attachments']]
    require(len(names)<=MAX_MEMBERS and len(set(n.casefold() for n in names))==len(names), 'duplicate/excessive hardware attachment paths')
    if j['test_id']=='HW-05' and j['result']=='PASS':
        cells = j['cells']
        observed = {(c['row'],c['column']) for c in cells}
        require(len(cells)==40 and observed=={(r,c) for r in range(1,11) for c in range(1,5)},
                'HW-05 PASS needs 40 unique observations')
        require(all(c['result']=='PASS' and c['command'] and c['controller_ack']
                    and c['board_state'] and c['mechanical_feedback'] and c['attachment'] in names for c in cells),
                'HW-05 PASS needs command/ACK/board/mechanism and linked original for every cell')
    return names


def object_size(value):
    return size_limit(value['size_bytes'])


def stored_object(data):
    h = digest(data)
    return {'sha256':h, 'size_bytes':len(data), 'storage_key':key(h)}


def locate(store, p):
    safe = store/path_name(p)
    require(safe.resolve().is_relative_to(store.resolve()), 'evidence path leaves approved store')
    return safe


def local_loader(store):
    def load(p, size, sha):
        target = locate(store, p)
        require(target.is_file(), f'missing object: {p}')
        return checked(read_file(target, size), size, sha, p)
    return load


def validate_hardware(entry, load):
    r = entry['record']
    raw = load(key(r['sha256']), min(object_size(r), MAX_CONTROL), r['sha256'])
    j = decode(raw); names = hardware_record(j)
    require(entry['record_id']==j['record_id'] and entry['test_id']==j['test_id']
            and entry['firmware']==j['firmware'] and entry['result_observed']==j['result'], 'hardware record association mismatch')
    refs = entry['attachments']
    require([x['source'] for x in refs]==names, 'hardware attachment association mismatch')
    require(r==stored_object(raw), 'record object identity mismatch')
    for x in refs:
        data = load(key(x['sha256']), object_size(x), x['sha256'])
        require(x=={'source':x['source'], **stored_object(data)}, 'attachment object identity mismatch')


def custody_record(j):
    require(j['workpackage_id']==WP and j['stage']=='CUSTODY-AUDIT', 'invalid custody checkpoint scope')
    require(re.fullmatch(r'[A-Za-z0-9_-]{1,64}', j['record_id']), 'invalid custody record ID')
    require(valid_utc(j['observed_utc']) and bool(j['executor']) and bool(j['limitations']), 'custody record missing audit context')
    subject(j['source'])
    require(j['qualification_decision']=='NONE_BY_TOOL', 'custody checkpoint cannot claim qualification')
    paths=[path_name(x) for x in j['attachments']]
    require(0<len(paths)<=MAX_MEMBERS and len({x.casefold() for x in paths})==len(paths), 'missing or duplicate custody attachments')
    return paths


def validate_custody(entry, specs, load):
    r=entry['record']
    raw=load(key(r['sha256']), min(object_size(r), MAX_CONTROL), r['sha256'])
    j=decode(raw); paths=custody_record(j)
    allowed={s['main'] for s in specs.values()} | {s['frozen'] for s in specs.values()}
    require(subject(j['source']) in allowed and entry['source']==j['source']
            and entry['record_id']==j['record_id'] and r==stored_object(raw), 'custody record association mismatch')
    require([r['source'] for r in entry['attachments']]==paths, 'custody attachment paths differ')
    for x in entry['attachments']:
        b=load(key(x['sha256']),object_size(x),x['sha256'])
        require(x=={'source':x['source'],**stored_object(b)},'custody attachment bytes differ')


def verify_manifest(document, specs, load):
    require(document['schema']==SCHEMA and document['workpackage_id']==WP and document['repository']==REPO, 'manifest context mismatch')
    ids = [i['evidence_id'] for i in document['members']]
    require(len(ids) == len(set(ids)), 'duplicate manifest evidence ID')
    archives, members = archive_rows(specs, load)
    require(document['archives']==archives and document['members']==members, 'archive/member provenance differs from frozen originals')
    duplicates = duplicate_report(members)
    require(document['duplicate_content']==duplicates, 'duplicate content inventory differs')
    hardware = document['hardware_records']
    require(len(hardware)<=MAX_MEMBERS and len({x['record_id'] for x in hardware})==len(hardware), 'duplicate/excessive hardware record IDs')
    for x in hardware:
        validate_hardware(x, load)
    custody = document.get('custody_records', [])
    require(len(custody)<=MAX_MEMBERS and len({x['record_id'] for x in custody})==len(custody), 'duplicate/excessive custody record IDs')
    for x in custody:
        validate_custody(x, specs, load)
    parent = document['previous_manifest_sha256']
    require(parent is None or hex_id(parent), 'invalid previous manifest pin')
    return {'archives_verified':len(archives), 'members_verified':len(members),
            'duplicate_content_groups':len(duplicates), 'hardware_record_objects_verified':len(hardware),
            'custody_record_objects_verified':len(custody), 'qualification_decision':'NONE_BY_TOOL'}


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, hdrs, newurl):
        del req, fp, code, msg, hdrs, newurl
        fail('redirect refused; configure the approved final origin')


def remote_reader(args):
    url = urllib.parse.urlsplit(args.remote)
    loopback = url.hostname in ('127.0.0.1','::1')
    require(url.hostname and not url.username and not url.password and not url.query and not url.fragment
            and url.scheme in ('http','https') and (url.scheme=='https' or loopback), 'approved HTTPS base URL required')
    require(url.scheme=='https' or args.allow_loopback_http, 'plaintext mode is restricted to explicit loopback rehearsal')
    require(not url.path or url.path=='/' or path_name(url.path.strip('/')), 'invalid base path')
    token = os.environ.get('ADH_EVIDENCE_READ_TOKEN')
    if token:
        require(url.scheme=='https' and re.fullmatch(r'[A-Za-z0-9._~+/-]+=*', token), 'invalid bearer/transport')
    context = ssl.create_default_context(cafile=args.ca_bundle)
    opener = urllib.request.build_opener(NoRedirect(), urllib.request.HTTPSHandler(context=context), urllib.request.ProxyHandler({}))
    def get(p, max_bytes):
        headers = {'Accept-Encoding':'identity'}
        if token:
            headers['Authorization'] = 'Bearer '+token
        request = urllib.request.Request(args.remote.rstrip('/')+'/'+path_name(p), headers=headers)
        try:
            with opener.open(request, timeout=20) as res:
                require(res.status == 200 and res.headers.get('Content-Encoding','identity')=='identity', 'unexpected HTTP status/encoding')
                return limited(res, max_bytes)
        except urllib.error.URLError as e:
            # Do not include server reply, credentials or opaque location in diagnostic output.
            code = getattr(e, 'code', None)
            fail(f'object retrieval failed ({code if code else "transport/TLS"}): {p}')
    return get


def publish_manifest(store, document):
    raw = encode(document)
    require(len(raw)<=MAX_CONTROL, 'manifest exceeds limit')
    sha = digest(raw)
    immutable_write(locate(store, manifest_key(sha)), raw)
    return sha


def manifest_data(store, sha):
    raw = read_file(locate(store, manifest_key(sha)))
    require(digest(raw)==sha, 'manifest pin mismatch')
    return decode(raw)


def execute(args):
    specs = archive_specs(args.indexes)
    load = local_loader(args.store)
    if args.mode == 'generate':
        files = {'r0':args.r0_archive, 'g01':args.g01_archive}
        def input_archive(p, size, sha):
            group = next(k for k,s in specs.items() if s['sha256']==sha)
            require(p==key(sha), 'unexpected object key')
            return checked(read_file(files[group],size),size,sha,group)
        archives, members = archive_rows(specs,input_archive)
        document = {'schema':SCHEMA,'repository':REPO,'workpackage_id':WP,
                    'archives':archives,'members':members,'duplicate_content':duplicate_report(members),
                    'hardware_records':[], 'previous_manifest_sha256':None}
        for a in archives:
            p,s,h = (a[k] for k in ('storage_key','size_bytes','sha256'))
            immutable_write(locate(args.store,p),input_archive(p,s,h))
        result = verify_manifest(document,specs,load)
        result['manifest_sha256'] = publish_manifest(args.store,document)
        return result
    sha = hex_id(args.manifest_sha256)
    if args.mode == 'retrieve':
        fetch = remote_reader(args)
        raw = fetch(manifest_key(sha),MAX_CONTROL)
        require(digest(raw)==sha, 'downloaded manifest pin mismatch')
        document=decode(raw)
        # Verify every downloaded object and its associations before publishing the manifest.
        fetched={}
        def fetch_object(p,size,expected):
            if p in fetched:
                return load(p,size,expected)
            b=checked(fetch(p,size),size,expected,p)
            immutable_write(locate(args.store,p),b)
            fetched[p]=True
            return b
        result=verify_manifest(document,specs,fetch_object)
        require(not locate(args.store,manifest_key(sha)).exists()
                or read_file(locate(args.store,manifest_key(sha)))==raw, 'existing manifest differs')
        immutable_write(locate(args.store,manifest_key(sha)),raw)
        result.update(manifest_sha256=sha,downloaded_objects=len(fetched),transport=urllib.parse.urlsplit(args.remote).scheme)
        return result
    document=manifest_data(args.store,sha)
    result=verify_manifest(document,specs,load)
    if args.mode in ('append-hardware','append-custody'):
        raw=read_file(args.record); j=decode(raw)
        if args.mode == 'append-hardware':
            names = hardware_record(j)
            require(j['firmware']=={'commit':hex_id(args.commit),'tree':hex_id(args.tree),
                                    'image_sha256':hex_id(args.image_sha256)}, 'observation differs from supplied verified target')
            dest = document['hardware_records']
            binding = {'test_id':j['test_id'],'firmware':j['firmware'],'result_observed':j['result']}
        else:
            names = custody_record(j)
            allowed = {s['main'] for s in specs.values()} | {s['frozen'] for s in specs.values()}
            require(subject(j['source']) in allowed, 'custody record source is not an indexed subject')
            dest = document.setdefault('custody_records', [])
            binding = {'source':j['source']}
        require(j['record_id'] not in {x['record_id'] for x in dest}, 'duplicate append record ID')
        refs=[]
        for name in names:
            b=read_file(locate(args.attachment_root,name),MAX_OBJECT); ref=stored_object(b)
            immutable_write(locate(args.store,ref['storage_key']), b)
            refs.append({'source':name,**ref})
        ref=stored_object(raw); immutable_write(locate(args.store,ref['storage_key']),raw)
        dest.append({'record_id':j['record_id'], **binding, 'record':ref,'attachments':refs})
        document['previous_manifest_sha256']=sha
        result=verify_manifest(document,specs,load)
        sha=publish_manifest(args.store,document)
    result['manifest_sha256']=sha
    return result


def main(argv=None):
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(required=True,dest='mode')
    for mode in ('generate','verify','retrieve','append-hardware','append-custody'):
        s=sub.add_parser(mode)
        s.add_argument('--indexes',type=Path,required=True,help='folder with both preserved public Evidence JSONs')
        s.add_argument('--store',type=Path,required=True)
        s.add_argument('--report',type=Path,required=True,help='new path outside repository; contains status but no token')
        if mode=='generate':
            s.add_argument('--r0-archive',type=Path,required=True)
            s.add_argument('--g01-archive',type=Path,required=True)
        else:
            s.add_argument('--manifest-sha256',required=True,help='pin from a trusted independent channel')
        if mode=='retrieve':
            s.add_argument('--remote',required=True,help='approved final HTTPS prefix (no credentials embedded)')
            s.add_argument('--ca-bundle',type=Path)
            s.add_argument('--allow-loopback-http',action='store_true')
        if mode in ('append-hardware','append-custody'):
            s.add_argument('--record',type=Path,required=True)
            s.add_argument('--attachment-root',type=Path,required=True)
        if mode=='append-hardware':
            for k in ('commit','tree','image-sha256'):
                s.add_argument('--'+k,required=True)
    args=p.parse_args(argv)
    for origin in (Path(__file__).resolve(), args.indexes.resolve()):
        repo = next((d for d in (origin, *origin.parents) if (d/'.git').exists()), None)
        if repo and any(p.resolve().is_relative_to(repo) for p in (args.report, args.store)):
            p.error('raw evidence store and audit outputs must be outside checkout')
    if args.report.exists():
        p.error('report already exists; use a new output path')
    report={'schema':'adh.r0.custody.audit.v1','workpackage_id':WP,'mode':args.mode,'started_utc':utc_now()}
    try:
        report.update(execute(args),integrity='PASS')
    except (ValueError, KeyError, TypeError, OSError, zipfile.BadZipFile) as e:
        report.update(integrity='FAIL',failure=str(e))
    report['finished_utc']=utc_now()
    immutable_write(args.report, encode(report))
    print(json.dumps(report,ensure_ascii=False))
    return 0 if report['integrity']=='PASS' else 1


if __name__=='__main__':
    sys.exit(main())
