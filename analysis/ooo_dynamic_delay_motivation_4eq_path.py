#!/usr/bin/env python3
"""Generate, run, and plot the four-equal-path dynamic-delay experiment.

Four foreground multipath flows initially share four equal-cost paths.  At
2.040 s, 20 ms after the flows start, link 1--3 changes in both directions
from the baseline 2-us delay to 2+delta us.  Path 0--3--1 is therefore delta
us slower than paths 0--2--1, 0--4--1, and 0--5--1, with no cross traffic.
"""

import ooo_dynamic_delay_motivation as experiment


experiment.__doc__ = __doc__
experiment.EXP = (
    experiment.SIM
    / "mix/MultipathTest/ooo_dynamic_delay_motivation_4eq_path"
)
experiment.CFG_DIR = experiment.EXP / "config"
experiment.RESULT_DIR = experiment.EXP / "result"
experiment.TOPOLOGY_SOURCE = experiment.CFG_DIR / "topology.txt"
experiment.NUM_LOGICAL_PATHS = 16
experiment.OOO_SEND_MAX_SKIP_PKTS = 300
experiment.Y_TICK_INTERVAL_PKTS = 40
experiment.IDEAL_CONTROLLER_FILE = (
    experiment.CFG_DIR / "ideal_controller.txt"
)
experiment.FAST_PATH_NEXT_HOPS = (2, 4, 5)
experiment.QUEUE_TRACE_NODES = (0, 2, 3, 4, 5)


if __name__ == "__main__":
    experiment.main()
