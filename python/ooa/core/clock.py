# Copyright (c) 2026 DataReel Software Development
# SPDX-License-Identifier: GPL-3.0-or-later
# Licensed under the GNU GPL v3 or later with the additional terms in
# NOTICE. Not financial advice: for data analysis only.

"""SimClock (cpp/src/core/clock.{h,cpp}): replay time that only moves forward to each event, or the wall clock live
(advance_to sleeps until the event's time). The wall clock and the sleep are injectable for tests."""
import time

from .types import K_NS_PER_SECOND


def system_wall():
    return time.time_ns()


def system_sleep(ns):
    time.sleep(ns / K_NS_PER_SECOND)


class SimClock:
    REPLAY = 'replay'
    LIVE = 'live'

    def __init__(self, mode, start, wall=None, sleep=None):
        self._mode, self._now, self._wall, self._sleep = mode, start, wall, sleep

    @classmethod
    def replay(cls, start):
        return cls(cls.REPLAY, start)

    @classmethod
    def live(cls, wall=system_wall, sleep=system_sleep):
        return cls(cls.LIVE, wall(), wall, sleep)

    def mode(self):
        return self._mode

    def now(self):
        return self._now if self._mode == self.REPLAY else self._wall()

    def advance_to(self, t):
        if self._mode == self.REPLAY:
            if t > self._now:
                self._now = t
            return self._now
        w = self._wall()
        while w < t:
            self._sleep(t - w)
            w = self._wall()
        return self._wall()
