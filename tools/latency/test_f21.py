import tempfile
import unittest
from pathlib import Path
import f21

class MeterTests(unittest.TestCase):
    def test_segments(self):
        def meter(seq, up):
            return f'\x1b[32mF21 run=r build=b cfg=c phase=A seq={seq} up={up} target=1800 heap=100 min=90\x1b[0m\n'
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'capture.log'
            p.write_text('RDMCTL STREAM frames=1 uptime 1000 ms heap=100\n'+meter(2,13)+meter(2,13)+ 'RDMCTL STREAM frames=731 uptime 20206 ms heap=100\n'+meter(1,3))
            rows, checks, digest = f21.read(p)
            self.assertEqual([r['segment'] for r in rows], [1,1,2])
            self.assertEqual(len(checks),1)
            self.assertEqual(len(digest),64)

    def test_rdm(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'capture.log'
            p.write_text('F21 run=r build=b cfg=c phase=B seq=1 up=10 target=7200 heap=100 min=90\n'
                         'RDMCTL GET DEVICE_INFO root: ret=19 ACK pid=0x0060 sub_device_count=8\n'
                         'RDMCTL SETSAME 0x8001 sub 1: ret=0 NACK reason=0x0005(UNSUPPORTED_COMMAND_CLASS) pid=0x8001\n'
                         'RDMCTL SUMMARY round 1: checks=2 fail=0 requests=2 noresp=0 total_req=2\n')
            rows, checks, _ = f21.read(p)
            self.assertEqual([r['kind'] for r in rows], ['F21','RDMCTL','RDMCTL','RDMCTL_SUMMARY'])
            self.assertEqual(rows[1]['sub_device_count'], '8')
            self.assertEqual(rows[2]['result'], 'NACK')
            self.assertEqual(rows[2]['reason'], '0x0005')
            self.assertEqual(rows[3]['total_req'], 2)

    def test_rdm_report_separate_runs(self):
        base = dict(source='writer.log', segment=1, run='B-01', kind='RDMCTL', operation='GET')
        rows = [dict(base, result='NACK'), dict(base, segment=2, run='B-02', result='ACK'),
                dict(base, segment=2, run='B-02', kind='RDMCTL_SUMMARY', round=1, requests=3, noresp=1)]
        replies, rounds = f21.rdm_report(rows)
        self.assertEqual(replies[0][4:7], [0,1,0])
        self.assertEqual(replies[1][4:7], [1,0,0])
        self.assertEqual(rounds[0][6:8], [3,1])

    def test_practical_outcomes(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'capture.log'
            p.write_text('F21 run=B-02 build=b cfg=c phase=B seq=1 up=10 target=7200 heap=100 min=90\n'
                         'RDMCTL DIAG 8 exactly A, A muted: DUB 05e0:25d5b155..05e0:25d5b155 -> NONE(no response) err=1\n'
                         'RDMCTL DISC branch 0000:00000000..03ff:ffffffff: NONE(no response) err=1\n'
                         'RDMCTL DISC mute 05e0:25d5b155: ACK err=0\n'
                         'RDMCTL GET 0x8002 sub 2: ret=0 NONE(no response) err=1 size=0\n'
                         'RDMCTL FAIL GET 0x8002 sub 2\n'
                         'RDMCTL GET PARAMETER_DESCRIPTION root 0x8009 (not existing): ret=0 NACK reason=0x0006(DATA_OUT_OF_RANGE) pid=0x0051\n')
            rows, _, _ = f21.read(p)
            for row in rows:
                row['source'] = 'writer.log'
            self.assertEqual(f21.outcome_report(rows), [['writer.log',1,'B-02',1,1,1,2,0,1]])

    def test_windows(self):
        base = dict(source='writer.log', segment=1, run='B-02', target=20)
        rows = [dict(base, kind='F21', up_s=t, heap=h) for t,h in [(10,100),(20,90),(30,80)]]
        rows += [dict(base, kind='STREAM', up_ms=t, frames=n) for t,n in [(10000,100),(20000,200),(21000,210),(31000,310)]]
        result = f21.windows(rows)
        self.assertEqual(result[0][5:], [10,20,2,90,2,10.0])
        self.assertEqual(result[1][5:], [30,30,1,80,2,10.0])

    def test_cumulative(self):
        base = dict(source='writer.log', segment=1, run='B-02', kind='RDMCTL_SUMMARY')
        a = dict(base, round=1, checks=68, fail=4, requests=62, noresp=1, total_checks=68, total_fail=4, total_req=62, total_noresp=1)
        b = dict(base, round=3, checks=77, fail=3, requests=62, noresp=0, total_checks=213, total_fail=10, total_req=186, total_noresp=1)
        c = dict(b, round=4, total_req=180)
        rows = f21.cumulative_report([a,b,c])
        self.assertEqual(rows[0][4:], [1,68,4,62,1,'OK'])
        self.assertEqual(rows[1][4:], [2,145,6,124,0,'Gap: aggregate only'])
        self.assertEqual(rows[2][-1], 'Counter inconsistency')

    def test_detail_report(self):
        base = dict(source='writer.log', segment=1, run='B-02')
        nack = dict(base, kind='RDMCTL', operation='SETALLREP', result='NACK', pid='0x8005', reason='0x0020')
        fail = dict(base, kind='RDMCTL_FAIL', description='SET ALL back ACK')
        a,b = f21.detail_report([nack,nack,fail,fail,dict(nack,segment=2)])
        self.assertEqual(a[0][-2:], ['0x0020',2])
        self.assertEqual(a[1][-1],1)
        self.assertEqual(b[0][-2:], ['SET ALL back ACK',2])

    def test_official_windows(self):
        base = dict(source='writer.log', segment=1, run='B', kind='RDMCTL', result='ACK')
        rows = [dict(base, log_time=t) for t in ('15:32:07','15:32:08','17:32:07','17:32:08')]+[base]
        result = f21.official_windows(rows,'15:32:08','17:32:08')
        self.assertEqual([(r[3],r[-2]) for r in result], [('startup',1),('official',2),('extended',1),('untimed',1)])
        with self.assertRaises(ValueError):
            f21.official_windows(rows,'17:32:08','15:32:08')
        with self.assertRaises(ValueError):
            f21.official_windows(list(reversed(rows)),'15:32:08','17:32:08')

    def test_midnight_and_history(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/'writer_2026-12-23.log'
            p.write_text('[23:59:57] RDMCTL GET old: ret=1 ACK\n'
                         '[23:59:58] F21 run=B build=b cfg=c phase=B seq=1 up=10 target=7200 heap=100 min=90\n'
                         '[00:00:01] RDMCTL GET new: ret=1 ACK\n'
                         '[00:00:02] F21 run=B build=b cfg=c phase=B seq=2 up=14 target=7200 heap=99 min=90\n')
            rows, checks, _ = f21.read(p)
            self.assertEqual(len(rows), 3)
            self.assertEqual(checks, [])
            self.assertEqual(rows[1]['log_datetime'], '2026-12-24T00:00:01')
            for row in rows:
                row['source'] = p.name
            result = f21.official_windows(rows, '2026-12-23T23:59:59', '2026-12-24T00:00:02')
            self.assertEqual([r[3] for r in result], ['startup','official','extended'])

if __name__ == '__main__':
    unittest.main()
