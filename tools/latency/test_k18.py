import unittest
import k18
class TestK18(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(k18.parse('K18DMX: up=1 seen=2 lost=3 unclear=4 events=5 maxdt=6')['k17_lost'],'3')
        self.assertEqual(k18.parse('K17E #4 s=1 c=0 i=0 1234567890abcdef')['trace_words'],1)
    def test_report(self):
        rows=[dict(k18.parse(f'K18DMX: up={u} seen={s} lost={l} unclear=0 events=0 maxdt=20'),source='a') for u,s,l in [(1,2,3),(1001,12,5),(2,1,0)]]
        result=k18.report(rows,lambda h,r: str(r))
        self.assertIn("10, 2, 0, 0, 20, 'not measured'",result)
        self.assertIn('unknown',result)
    def test_trace_decode(self):
        rows=[dict(k18.parse(x),source='a',line=i) for i,x in enumerate(['K17H #1 s=1 n=9 n0=2 n1=0','K17E #2 s=1 c=0 i=0 fffffffe10000001 0000000260000002'])]
        decoded,checks=k18.trace_rows(rows)
        self.assertEqual(checks,[])
        self.assertEqual(decoded[1][6:9],[4,'mark',2])
        self.assertTrue(k18.trace_rows(rows[:1])[1])
    def test_controller_aux(self):
        import lat
        self.assertEqual(lat.parse('RDMCTL   sub 1')['kind'],'CTL_SUB')
        self.assertEqual(lat.parse('RDMCTL ===== round')['kind'],'CTL_BOUNDARY')
    def test_signed_cycle_delta(self):
        self.assertEqual(k18.signed_cycle_delta(2, 0xfffffffe), 4)
        self.assertEqual(k18.signed_cycle_delta(0xfffffffe, 2), -4)
        self.assertEqual(k18.snapshot_relative_us(240, 0, 240), 1)
        with self.assertRaises(ValueError):
            k18.snapshot_relative_us(0, 0, 0)

    def test_snapshot_relative_trace(self):
        rows=[dict(k18.parse(x),source='a',line=i) for i,x in enumerate(['K17H #1 s=1 n=9 n0=1 n1=0 ccs0=240','K17E #2 s=1 c=0 i=0 0000000010000001'])]
        decoded,checks=k18.trace_rows(rows)
        self.assertEqual(checks,[])
        self.assertEqual(decoded[0][10],-1)

    def test_calibration_wrap(self):
        h={'k17_ts':'20000000','k17_ccs0':str((20000000*240)&0xffffffff)}
        self.assertEqual(k18.calibrated_time((20000000*240-240)&0xffffffff,h,0,[(1000000,240000000,480)]),(19999999.0,2.0))
        self.assertEqual(k18.calibrated_time(0,h,0,[]),('',''))

    def test_task_intervals(self):
        def row(i,t,event='task',payload=0x300012,core=0):
            return ['a',1,9,core,i,0,0,event,payload,'',t,'','']
        spans=k18.task_intervals([row(0,0),row(1,1,'isr_enter'),row(2,3),row(4,5),row(5,6,core=1),row(6,7)])
        self.assertEqual(len(spans),1)
        self.assertEqual(spans[0][6:],[18,3,0,3,3])

    def test_interrupt_intervals(self):
        def row(i,t,event,payload=0):
            return ['a',1,9,0,i,0,0,event,payload,'',t,'','']
        spans=k18.interrupt_intervals([row(0,0,'isr_exit'),row(1,1,'isr_enter',7),row(2,2,'isr_enter',8),row(3,3,'isr_exit'),row(4,5,'isr_sched'),row(5,6,'isr_enter',9),row(7,8,'isr_exit')])
        self.assertEqual([s[6:] for s in spans],[[8,2,2,3,1,'isr_exit'],[7,1,1,5,4,'isr_sched']])

    def test_combined_intervals(self):
        def r(i,t,event):
            return ['a',1,9,0,i,0,0,event,1,'',t,'','']
        trace=[r(0,0,'task'),r(1,1,'isr_enter'),r(2,2,'isr_enter'),r(3,3,'isr_exit'),r(4,5,'isr_exit'),r(5,8,'task')]
        self.assertEqual(k18.combined_intervals(trace)[0][-3:],[4,4,'observed spans only'])
        trace.insert(0,r(-1,-1,'isr_exit'))
        self.assertEqual(k18.combined_intervals(trace)[0][-2:],[ '', 'unmatched ISR boundary'])
