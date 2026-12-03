import zipfile, io, pathlib, tempfile
from pypdf import PdfReader
z = zipfile.ZipFile('hardware/yn028-ml307r/vendor/野牛-YN028-ML307R-AT.zip')
out = pathlib.Path(tempfile.mkdtemp(prefix='adh-network-vendor-'))
print('Extracted vendor text directory:', out)
for i, n in enumerate(z.namelist()):
    try:
        decoded = n.encode('cp437').decode('gbk')
    except UnicodeError:
        decoded = n
    if n.endswith('.pdf') and any(s in decoded for s in ['HTTP_HTTPS', 'SSL用户', 'AT_Commands', '产品说明']):
        text = '\n'.join('PAGE '+str(j+1)+'\n'+(p.extract_text() or '') for j, p in enumerate(PdfReader(io.BytesIO(z.read(n))).pages))
        out.joinpath(str(i)+'.txt').write_text(text, encoding='utf-8')
        print(i, n)
