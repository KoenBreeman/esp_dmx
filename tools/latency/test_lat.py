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


if __name__=="__main__":
    unittest.main()
