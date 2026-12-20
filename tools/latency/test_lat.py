import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
import lat


class Tests(unittest.TestCase):
    def demo(self,name):
        return lat.read(Path(__file__).with_name("demo")/(name+".txt"))

    def test_merge(self):
        rows, notes, ignored = self.demo("fix11_measure104")
        self.assertEqual((len(rows),notes,ignored),(6,[],0))
        late = [d for d in rows if d["kind"]=="LATE"]
        self.assertEqual([d["wait_us"] for d in late],[44,60,83])
        self.assertEqual([d["cores"] for d in late],["0/0","1/1","1/1"])
        self.assertTrue(all("ready_us" not in d for d in late))

    def test_controller(self):
        rows = self.demo("fix11_main08")[0]
        self.assertEqual([r["result"] for r in rows[:5]],["ACK","NONE","NACK","NONE","ACK"])
        self.assertEqual(rows[1]["pid"],"0x8006")
        self.assertEqual(rows[3]["sub"],"4")

    def test_samples(self):
        rows,notes,_ = self.demo("fix11_measure08")
        self.assertIn("#70",notes[0])
        self.assertEqual(rows[1]["wait_us"],167)
        self.assertEqual(rows[2]["ready_us"],2046)
        self.assertEqual(rows[4]["requests"],"252")
        self.assertEqual(rows[5]["silent"],"1")

    def test_legacy(self):
        a = self.demo("fix10_measure08")[0]
        self.assertEqual(a[1]["warning_us"],3428)
        self.assertEqual(a[2]["handler_us"],2085)
        self.assertEqual(len(a),8)

    def test_modern_synthetic(self):
        d = lat.parse("RDM PID 0x0050 cc=0x20 size=234 reason=deadline request_age_us=2100")
        self.assertEqual((d["cc"],d["age_us"],d["reason"]),("GET",2100,"deadline"))

    def test_rank(self):
        self.assertEqual(lat.stats(range(1,101)),[100,50,95,99,100])
        self.assertEqual(lat.stats([8]),[1,8,8,8,8])

    def test_checks(self):
        with TemporaryDirectory() as tmp:
            p = Path(tmp)/"test.txt"
            line = self.demo("fix11_measure104")[0][1]["raw"]
            p.write_text(line+"\n"+line+"\nMESS bad",encoding="utf-8-sig")
            rows,notes,ignored = lat.read(p)
            self.assertEqual((len(rows),len(notes),ignored),(1,3,1))

    def test_export(self):
        self.assertTrue(lat.safe("=SUM(1)").startswith("'"))
        self.assertEqual(lat.esc("<x>"),"&lt;x&gt;")



# K14W and K14S are synthetic because the author published only format strings.
WRAP = ("K14W #1: definitions wrapped: 11 unique, 115 entries replaced, 0 failed, "
        "721 us | rdm_rx core affinity -1 priority 2 | sub-devices 104 | ring 512 records")
SUMMARY = ("K14S #3: records 1 (n 210..210), ring overflow 0, batch max 44 us | loop max us: "
           "total 800 rxcb 0 drain 20 reg 4 s2n 1 n2s 1 wrap 0 tmo 1 pub 773 | long loops 0 (not stored 0)")


class K14Tests(unittest.TestCase):
    def setUp(self):
        self.base = Path(__file__).with_name("demo")
        self.raw = self.base/"k14b_104_excerpt.txt"
        self.losses = self.base/"k14_missing.txt"
        self.lines = self.raw.read_text(encoding="utf-8").splitlines()
        self.req = self.lines[5].replace("#221", "#2")

    def capture(self,*lines):
        with TemporaryDirectory() as tmp:
            p = Path(tmp)/"run.txt"
            p.write_text("\n".join(lines),encoding="utf-8")
            return lat.read(p)

    def test_published_counts(self):
        rows, notes, ignored = lat.read(self.losses)
        self.assertEqual((len(rows),notes,ignored),(60,[],0))
        for run,devices,count,silent in [('K14a','8',14,1),('K14a','104',16,1),
                                          ('K14b','8',12,5),('K14b','104',18,5)]:
            group = [d for d in rows if d['run']==run and d['devices']==devices]
            self.assertEqual((len(group),sum(r['result']=='silent' for r in group)),(count,silent))
        self.assertEqual(sum(r['result']=='silent' and r['mutex_at_us']>=2000 for r in rows),9)
        self.assertEqual(sum('ready_us' in r for r in rows),43)
        self.assertEqual(sum(r.get('ready_us',0)>=1694 for r in rows),42)

    def test_k14r(self):
        rows, notes, ignored = lat.read(self.raw)
        self.assertEqual((len(rows),len(notes),ignored),(11,4,0))
        r = rows[6]
        self.assertEqual((r['pid'],r['cc'],r['result'],r['buffer_rsp']),('0x0050','GET','NO','ACK'))
        self.assertEqual([r[k] for k in ('wait_us','dispatch_us','handler_us','return_us')],[35,162,4042,1060])
        self.assertEqual(r['loop_match'],'inside')
        self.assertEqual((rows[4]['pub'],rows[4]['total']),(68797,69071))

    def test_k14_no_handler(self):
        d = lat.parse(self.lines[-1])
        self.assertNotIn('handler_us', d)
        self.assertNotIn('ready_us',d)
        self.assertEqual((d['without_handler_us'],d['cores'],d['valid'],d['own'],d['rx_error']),
                         (182,'11-1',1,1,0))

    def test_setup_and_batch(self):
        rows,notes,n = self.capture(WRAP,self.req,SUMMARY)
        self.assertEqual((notes,n),([],0))
        self.assertEqual((rows[0]['affinity'],rows[0]['devices'],rows[2]['batch_max']),(-1,104,44))

    def test_incomplete(self):
        rows,notes,n = self.capture(WRAP.replace('0 failed','2 failed'),SUMMARY.replace('overflow 0','overflow 3'))
        self.assertEqual(len(notes),4)
        self.assertEqual(self.capture('K14R #1 n=45 truncated')[2],1)

    def test_boundary_and_late_print(self):
        for t,expected in [(63300,'boundary'),(63369,'boundary'),(63371,'unobserved'),(63360,'inside')]:
            rows,_,_ = self.capture(self.req.replace('63302',str(t)),self.lines[4])
            self.assertEqual(rows[0]['loop_match'],expected)

    def test_sentinels_and_flags(self):
        d = lat.parse(self.req.replace("rx=263","rx=-2"))
        self.assertTrue(d['invalid'])
        self.assertNotIn('task_us',d)
        self.assertTrue(lat.parse(self.req.replace('fl=79','fl=78'))['inconsistent'])
        self.assertIsNone(lat.parse(self.req.replace('core=1111','core=11?1')))

    def test_controller_not_assumed(self):
        d = lat.parse(self.req.replace('dst=A','dst=B').replace('rsp=1 ','rsp=16 '))
        self.assertEqual((d['target'], d['buffer_rsp']),('B','DUB'))
        self.assertEqual(lat.parse(self.req.replace('rsp=1 ','rsp=3 '))['buffer_rsp'],'NACK')

    def test_repeated_record(self):
        rows,notes,_ = self.capture(self.req,self.req.replace('#2','#3'))
        self.assertEqual(len(rows),1)
        self.assertIn('duplicate request',notes[0])

    def test_exports(self):
        import csv
        with TemporaryDirectory() as tmp:
            out = Path(tmp)
            self.assertTrue(lat.analyze([self.raw,self.losses],out))
            with (out/"events.csv").open(encoding="utf-8-sig") as f:
                self.assertEqual(len(list(csv.DictReader(f))),71)
            with (out/"stats.csv").open(encoding="utf-8-sig") as f:
                rows = list(csv.DictReader(f))
            self.assertEqual({r['scope'] for r in rows if r['kind']=='K14-loss'},{'ALL','sub','root'})
            report = (out/'report.html').read_text(encoding='utf-8')
            self.assertIn("4042",report)
            self.assertIn("99.60%",report)


if __name__=="__main__":
    unittest.main()
