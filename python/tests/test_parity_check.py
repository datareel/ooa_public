# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""The pricing parity check itself: it must fail on a changed answer and on a missing one."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
from ooa.parity import pricing_cases as pc  # noqa: E402


class ParityCheck(unittest.TestCase):
    def run_check(self, cases, cpp_lines):
        with tempfile.TemporaryDirectory() as d:
            c, o = os.path.join(d, 'c'), os.path.join(d, 'o')
            open(c, 'w').write('\n'.join(cases) + '\n')
            open(o, 'w').write('\n'.join(cpp_lines) + '\n')
            return pc.check(c, o)

    def answer_line(self, case):
        kind, cid, vals = pc.python_answer(case)
        return ' '.join([kind, cid] + [repr(v) if isinstance(v, float) else str(v) for v in vals])

    def test_equal_passes_changed_and_missing_fail(self):
        case = 'bsm c1 C 100.0 105.0 0.5 0.04 0.01 0.3'
        good = self.answer_line(case)
        self.assertEqual(self.run_check([case], [good]), 0)
        w = good.split()
        w[2] = repr(float(w[2]) * (1 + 1e-9))
        self.assertEqual(self.run_check([case], [' '.join(w)]), 1)
        self.assertEqual(self.run_check([case], ['bsm other 0 0 0 0 0 0 0']), 1)

    def test_iv_status_must_match(self):
        case = 'ivb c2 C 100.0 80.0 0.5 0.05 0.0 0.3 15.0'
        good = self.answer_line(case)
        self.assertEqual(self.run_check([case], [good]), 0)
        self.assertEqual(self.run_check([case], [good.replace('below_intrinsic', 'ok')]), 1)


if __name__ == '__main__':
    unittest.main()
