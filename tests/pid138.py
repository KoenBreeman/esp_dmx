from pathlib import Path
import re, subprocess, csv
source = Path('src/rdm/v51/rdm_v51_shapes.inc')
actual = {}
for row in source.read_text().splitlines():
    match = re.search(r'\{(0x\w+),(0x\w+),.*?/\* (\w+) ', row)
    if match:
        pid, cc, name = match.groups()
        key = (int(pid,16), int(cc,16))
        assert key not in actual
        actual[key] = name
expected = {}
seen = set()
for pdf in Path('../esp_dmx/validation/standards').rglob('*.pdf'):
    if not pdf.name.startswith(('ANSI E1.20 ', 'ANSI E1.37-5 ', 'E1-37-1_')) or pdf.name in seen:
        continue
    seen.add(pdf.name)
    content = subprocess.check_output(['pdftotext','-layout',pdf,'-']).decode()
    for page, data in enumerate(content.split(chr(12)),1):
        # The E1.20 table wraps the numeric cell below the PID label.
        data = re.sub(r'(NACK_DESCRIPTION)[^\n]*\n +0x0057', r'\1 0x0057', data)
        for line in data.splitlines():
            match = re.search(r'([A-Z][A-Z_0-9]+) +0x([A-Fa-f0-9]{4})\b',line)
            if not match:
                continue
            name, code = match.groups()
            if name.endswith('_'):
                suffix = {'SUB_DEVICE_STATUS_REPORT_':'THRESHOLD',
                          'OUTPUT_RESPONSE_TIME_':'DESCRIPTION',
                          'MODULATION_FREQUENCY_':'DESCRIPTION'}.get(name)
                if suffix and suffix in data:
                    name += suffix
            pid = int(code,16)
            if name.startswith('DISC_') and pid in (1,2,3):
                classes = [0x10]
            else:
                classes = [0x20 if i.start() < 9 else 0x30 for i in re.finditer('[\u2713\uf0fc]',line[:match.start()])]
            for cc in classes:
                expected[(pid,cc)] = (name,pdf.name,page)
assert actual and len(seen)==3
with open('docs/pid138.csv','w',encoding='utf8',newline='') as f:
    writer=csv.writer(f,lineterminator=chr(10))
    writer.writerow(['pid','cc','source','table','document','pdf_page'])
    for key in sorted(actual.keys() | expected.keys()):
        writer.writerow(['%04X'%key[0],'%02X'%key[1],actual.get(key,''),*expected.get(key,('','',''))])
print(len(actual),len(expected),len(actual.keys()-expected.keys()),len(expected.keys()-actual.keys()))
assert actual == {k:v[0] for k,v in expected.items()}, "PID/CC catalog mismatch"
