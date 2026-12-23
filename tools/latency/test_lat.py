import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
import lat


class Tests(unittest.TestCase):
    def demo(self,name):
        return lat.read(Path(__file__).with_name("demo")/(name+".txt"))

    def test_review_regressions(self):
        lines = (Path(__file__).with_name("demo") / "k14b_104_excerpt.txt").read_text().splitlines()
        loop, req = lines[4:6]
        import re
        def change(line, **fields):
            for k, v in fields.items():
                line = re.sub(rf"\b{k}=\S+", f"{k}={v}", line)
            return line
        with TemporaryDirectory() as t:
            p = Path(t) / "capture.txt"
            p.write_text(loop + "\n" + change(req, fl="78", t=63330) + "\n")
            rows, notes, _ = lat.read(p)
            self.assertTrue(rows[-1]["invalid"])
            self.assertEqual(rows[-1]["loop_match"], "inside")
            p.write_text(change(req, dn=2000000000) + "\n")
            self.assertTrue(lat.read(p)[0][0]["invalid"])
            p.write_text(change(loop, t=4294967290) + "\n" + change(req, t=5) + "\n")
            self.assertTrue(any("device clock" in n for n in lat.read(p)[1]))
            p.write_text((req + "\n") * 200)
            out = Path(t) / "out"
            lat.analyze([p], out)
            self.assertIn("Eerste 100 van", (out / "report.html").read_text(encoding="utf-8"))
            self.assertGreaterEqual(len((out / "checks.csv").read_text().splitlines()), 200)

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
# Published K15 loss rows, with original spacing and missing-handler markers.
K15_LOSSES = (
    "K15a    104 n=1467  GET  pid 0x0060 sub 1     lost   core 11-1 | rx   395 mx   474 he     - hr     - dn  5512 | exit -           | NACK expected",
    " K15z      8 n=2085  SET  pid 0x8005 sub 65535 silent core 11-1 | rx  1673 mx  1737 he     - hr     - dn  2112 | exit expired     | SET 0xFFFF (ALL)",
    " K15zmax 104 n=505   GET  pid 0x00C0 sub 0     lost   core 1110 | rx   213 mx   260 he   450 hr  1010 dn  4209 | exit send_failed | SOFTWARE_VERSION_LABEL",
)
# Synthetic K15Z line, following the published printf format and enum.
COUNTERS = ("K15Z #2 up=60000 calls=4 guard=0 mux_busy=0 controller_busy=0 no_pending=0 not_owner=0 "
            "lease_invalid=0 not_rdm=0 stale=0 expired=1 answerless_ineligible=0 not_target=0 no_response=1 "
            "send_failed=1 tx_timeout=0 sent=1")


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

    def test_k15_published_losses(self):
        rows, notes, ignored = self.capture(*K15_LOSSES)
        self.assertEqual((len(rows),notes,ignored),(3,[],0))
        self.assertEqual([r.get('reason') for r in rows],[None,'expired','send_failed'])
        self.assertEqual([r['run'] for r in rows],['K15a','K15z','K15zmax'])
        self.assertEqual(rows[1]['without_handler_us'],375)
        self.assertNotIn('ready_us',rows[1])
        self.assertEqual((rows[2]['ready_us'],rows[2]['return_us']),(1010,3199))

    def test_k16_request(self):
        line = 'K14R #15 n=14 t=60234 cc=20 pid=00C0 sub=0 tn=13 dst=A sent=0 rsp=1 nack=0 hsz=43 core=0000 hc=1 fl=78 rx=610 mx=667 he=1065 hr=1946 dn=3186 ex=13.7 si=2019 s1=2272 s2=2294 sf=- so=0 wt=0 nv=- ri=- rf=- sc=0 sq=-'
        d = lat.parse(line)
        self.assertEqual((d['reason'], d['send_exit'], d['si']), ('send_failed', 'deadline', 2019))
        self.assertIsNone(lat.parse(line.replace('ex=13.7', 'ex=13.99')))
        self.assertIsNone(lat.parse(line.replace(' sq=-', '')))

    def test_k16_counter(self):
        line = 'K16N #2 up=120008 calls=151 guard=0 mux_busy=0 not_owner=0 wait_sent=0 no_notify=0 too_early=0 deadline=4 final_disabled=0 final_controller=0 final_stale=0 final_expired=0 final_rx_int=0 final_rx_fifo=0 sent=147'
        rows, notes, ignored = self.capture(line)
        self.assertEqual((len(rows), notes, ignored), (1, [], 0))
        self.assertEqual(rows[0]['deadline'], 4)
        rows, notes, _ = self.capture(line.replace('calls=151', 'calls=152'))
        self.assertTrue(rows[0]['invalid'])

    def test_k15_exit_codes(self):
        expected = ('guard mux_busy controller_busy no_pending not_owner lease_invalid not_rdm stale expired '
                    'answerless_ineligible not_target no_response send_failed tx_timeout sent').split()
        for code, reason in enumerate(expected, 1):
            line = self.req if code == 15 else self.req.replace('sent=1','sent=0').replace('fl=79','fl=78')
            d = lat.parse(line+f' ex={code}')
            self.assertEqual((d['kind'],d['exit_code'],d['reason']),('K14R',code,reason))
            self.assertNotIn('inconsistent',d)
        for code in (0,16,-1):
            self.assertIsNone(lat.parse(self.req+f' ex={code}'))
        self.assertTrue(lat.parse(self.req+' ex=13')['inconsistent'])

    def test_k15_counter_namespace(self):
        rows,notes,ignored = self.capture(WRAP,COUNTERS,self.req+' ex=15',SUMMARY)
        self.assertEqual((len(rows),notes,ignored),(4,[],0))
        self.assertEqual((rows[1]['calls'],rows[1]['expired']),(4,1))
        self.assertEqual(rows[2]['reason'],'sent')

    def test_k15_bad_counters(self):
        rows,notes,ignored = self.capture(COUNTERS,COUNTERS.replace('#2','#3').replace('calls=4','calls=5'),
                                          COUNTERS.replace('#2','#4').replace('up=60000','up=10'))
        self.assertEqual((len(rows),len(notes),ignored),(3,2,0))
        self.assertTrue(all(r.get('invalid') for r in rows[1:]))
        for bad in (COUNTERS.replace(' sent=1',''), COUNTERS+' sent=1', COUNTERS.replace('expired=1','expired=-1')):
            self.assertIsNone(lat.parse(bad))

    def test_k15_malformed_and_handler_sentinel(self):
        for bad in (self.req+' ex=', self.req+' ex=15 garbage', self.req+' ex=15 ex=15'):
            self.assertIsNone(lat.parse(bad))
        rows,notes,ignored = self.capture(self.req.replace('hr=1105','hr=-1')+' ex=15')
        self.assertTrue(rows[0]['invalid'])
        self.assertEqual(lat.summarize(rows),[])
        self.assertEqual(ignored,0)
        self.assertTrue(any('invalid timing' in n for n in notes))

    def test_k15_exports(self):
        import csv
        with TemporaryDirectory() as tmp:
            p = Path(tmp)/'k15.txt'
            p.write_text('\n'.join((*K15_LOSSES,COUNTERS,self.req+' ex=15')),encoding='utf-8')
            out = p.parent/'out'
            self.assertTrue(lat.analyze([p],out))
            with (out/'events.csv').open(encoding='utf-8-sig') as f:
                self.assertEqual(len(list(csv.DictReader(f))),5)
            report = (out/'report.html').read_text(encoding='utf-8')
            for value in (lat.VERSION,'send_failed','expired','K15Z','n &lt; 100','Geen automatisch verliespercentage'):
                self.assertIn(value,report)


if __name__=="__main__":
    unittest.main()
