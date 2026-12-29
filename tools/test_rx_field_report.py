import unittest
from rx_field_report import events


class FieldTest(unittest.TestCase):
    def test_independent_samples(self):
        rows = list(events([
            "23:59:57.000 [Session] launch start gameId=private",
            "23:59:58.000 [PadBind] original=4 disabled=0 attempt=1 accepted=1 current=2",
            "00:00:01.000 [Perf] avq(sz=1 drop=3 resync=0 ovf=1 pskip=2 fps=0) pad(id=2 mask=1 changes=3 pressedPkts=2)",
            "00:00:02.000 [Draw] ms=5000 fresh=290 draws=300 maxGapUs=111000 gaps100ms=1",
            "00:00:03.000 [Session] launch start gameId=private",
            "00:00:04.000 [Video] reference broken",
        ]))
        self.assertEqual(len(rows), 4)
        self.assertEqual(rows[0]["id"], "2")
        self.assertEqual(rows[1]["pressed_pkts"], "2")
        self.assertEqual(rows[2]["fresh_fps"], 58)
        self.assertEqual(rows[3]["session"], 2)
        self.assertNotIn("private", str(rows))

    def test_legacy_is_not_a_zero_fps_sample(self):
        rows = list(events(["10:00:00.000 [Perf] avq(sz=4 drop=55 ovf=4 pskip=51 fps=0)"]))
        self.assertEqual(rows[0]["drop"], "55")
        self.assertNotIn("fresh_fps", rows[0])
        self.assertNotIn("pressed_pkts", rows[0])

    def test_refactor(self):
        rows = list(events([
            "01:00:00.000 [RttPath] MHz=1020/307/1331 media=12400 recvTotalUs=4900000 hbSendUs=300 echoes=0 echoAgeMs=-1",
            "01:00:01.000 [Perf] avq(sz=1 drop=2 ovf=0 pskip=2 hold=1 burst=3 fps=60) pad(count=1 id=4 changes=24 pressedPkts=9)",
            "01:00:02.000 [Srtp] ok=12000 fail=3100 rtcpOk=20 rtcpFail=4 resets=1 resetEn=1 rtpE10=3000 rtcpE10=4",
        ]))
        self.assertEqual(rows[0]["recvTotalUs"], "4900000")
        self.assertEqual(rows[0]["cpu"], "1020")
        self.assertEqual(rows[0]["echoAgeMs"], "-1")
        self.assertEqual(rows[1]["id"], "4")
        self.assertEqual(rows[1]["count"], "1")
        self.assertNotIn("mask", rows[1])
        self.assertEqual(rows[2]["kind"], "srtp")
        self.assertEqual(rows[2]["srtp_fail"], "3100")
        self.assertEqual(rows[2]["srtp_resets"], "1")
        self.assertEqual(rows[2]["srtp_errs"], "rtpE10=3000 rtcpE10=4")
