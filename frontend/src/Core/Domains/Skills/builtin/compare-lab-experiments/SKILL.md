---
name: compare-lab-experiments
description: Compare two Intelligence Lab runs or candidates fairly - paired by case, with coverage, gates and uncertainty - and say whether the difference is real. Use when asked which experiment, model, prompt or setting is better.
metadata:
  archivist-family: lab
---

1. Get both runs' results with `lab_status` (wait for completion; don't poll repeatedly).
2. Compare only cases both runs completed. Report coverage: how many cases each run finished and how many are paired.
3. Check the gates first: leaks, budget overruns, privacy failures. A candidate that fails a gate isn't better, whatever its score.
4. Look at paired differences: cases won, lost, tied. With few cases or overlapping intervals, the honest verdict is "no clear difference".
5. Note whether the cases were held out. Results on cases used to tune the candidate don't show it generalises.
6. Read two or three of the losses to say why the candidate lost them.

Report: verdict (better / worse / no clear difference / incomplete), coverage, gate results, score difference with its interval, and the examples behind it.
