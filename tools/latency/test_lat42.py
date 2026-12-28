import unittest
import lat42

class Outcomes(unittest.TestCase):
    def test_outcomes(self):
        base = dict(source='a.log', kind='K14R', cc='GET', pid='0x0050', target='A', sub='0')
        rows = [dict(base, result='YES'), dict(base, result='NO', reason='expired', exit_code=10, invalid=1), dict(base, result='NO', inconsistent=1), dict(base, source='r_2_interrupted.log', result='NO')]
        t = lat42.tables(rows)
        self.assertEqual(t['response_outcomes.csv'][1][-4:], [1,1,2,50.0])
        self.assertEqual(len(t['deadline_events.csv']), 2)
        self.assertEqual(t['response_failures.csv'][1][-4:], [10,'expired','unknown',1])
        self.assertEqual(len(t['comparison_exclusions.csv']), 3)
    def test_controller_overlap(self):
        base = dict(source='a.log', line=1, result='NONE')
        t = lat42.tables([dict(base, kind='CTL'), dict(base, kind='RDMCTL', operation='GET'), dict(base, kind='RDMCTL', line=2, operation='GET', result='NACK')])
        self.assertEqual(t['controller_outcomes.csv'][1][-7:], [0,1,1,0,0,2,50.0])
    def test_deadline_families(self):
        t = lat42.tables([dict(source='a', kind='K15-loss', reason='expired'), dict(source='a', kind='K14R', result='NO', send_exit='deadline')])
        self.assertEqual(len(t['deadline_events.csv']),3)
    def test_empty(self):
        self.assertTrue(all(len(v)==1 for v in lat42.tables([]).values()))

class RamsetExtensions(unittest.TestCase):
    def test_functional(self):
        import lat
        row=lat.parse('RDMFKT SUMMARY requests=100 lost=2')
        self.assertEqual(row['functional_lost'],2)
        self.assertEqual(len(lat42.tables([dict(row,source='fkt.log')])['functional_results.csv']),2)
    def test_survivor_and_interval(self):
        base=dict(source='a',kind='K14R',cc='GET',pid='0x0050')
        rows=[dict(base,result='YES',ready_us=100),dict(base,result='NO'),dict(base,result='YES',invalid=1)]
        t=lat42.tables(rows)['loss_latency.csv']
        self.assertEqual(t[1][5],'SUPPORTED_PARAMETERS')
        self.assertEqual(t[1][-6:],[1,100,100,100,100,1])
        self.assertGreater(lat42.wilson(0,10248)[1],0)
    def test_deadline_unlinked(self):
        r=dict(source='a',kind='K15-loss',reason='expired',req=1)
        self.assertIn('unlinked_loss_table',lat42.tables([r])['deadline_correlation.csv'][1])
    def test_completeness(self):
        rows=[dict(source='a',kind='K15Z',calls=154309,expired=1),dict(source='a',kind='K16N',calls=105739,deadline=13,final_expired=4)]
        self.assertEqual(lat42.tables(rows)['capture_completeness.csv'][1][5:11],[0,154309,1,105739,13,4])

class RealFormat(unittest.TestCase):
    def test_summary(self):
        r=lat42.functional('RDMFKT SUMMARY round 5: pass=17 fail=0 requests=1738 lost=5 uptime=406884 heap=172256')
        self.assertEqual((r['functional_passed'],r['functional_failed'],r['functional_requests']), (17,0,1738))
    def test_broadcast(self):
        r=lat42.functional('RDMFKT PASS SETALL broadcast UID: answer=NONE (broadcast, no answer expected)')
        self.assertEqual(r['expected_silence'],1)
    def test_capture(self):
        import lat
        rows=[dict(lat.parse('RDMCTL GET 0x8001 sub 1: ret=0 INVALID'),source='a',line=1),dict(lat.parse('RDMCTL GET 0x8001 sub 1: ret=2 ACK'),source='a',line=2)]
        self.assertEqual(lat42.tables(rows)['controller_capture_totals.csv'][1][5:9],[2,0,1,1])
