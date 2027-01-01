import hashlib,io,json,re,subprocess,zipfile
from pathlib import Path
root=Path('../esp_dmx')
rows=[]
errors=[]
archives={}
def scan(path,data):
    if data.startswith(b'PK\x03\x04') and not path.lower().endswith('.docx'):
        digest=hashlib.sha256(data).hexdigest()
        if digest in archives:
            rows.append([path,digest,'identical archive: '+archives[digest]])
            return
        archives[digest]=path
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            for info in z.infolist():
                if not info.is_dir():
                    scan(path+'!'+info.filename,z.read(info))
    elif b'%PDF-' in data[:1024] or path.lower().endswith('.pdf'):
        result=subprocess.run(['pdftotext','-layout','-','-'],input=data,capture_output=True)
        s=' '.join(result.stdout.decode(errors='replace').split())
        rows.append([path,hashlib.sha256(data).hexdigest(),s[:230],re.findall(r'E1[. -]37[. -]4.{0,60}',s,re.I)[:3]])
        if not s:
            errors.append(path)
    elif path.lower().endswith(('.md','.txt','.json','.csv','.patch','.log','.html','.py')):
        if re.search(rb'E1[. _-]37[. _-]4|file transfer control|firmware transfer',data,re.I):
            rows.append([path,hashlib.sha256(data).hexdigest(),'reference'])
for p in root.rglob('*'):
    if p.is_file():
        try:
            scan(p.relative_to(root).as_posix(),p.read_bytes())
        except Exception as e:
            errors.append(str(p)+str(e))
Path('docs/norms138.json').write_bytes(json.dumps(dict(records=rows,errors=errors,archives=len(archives)),indent=2).encode()+b'\n')
print(len(rows),len(archives),errors[:3])
