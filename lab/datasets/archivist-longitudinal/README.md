# Archivist longitudinal benchmark

Six months of one person using Archivist, replayed day by day through the
app's own code (`timeline.yaml`; format in
`frontend/src/Core/Domains/Lab/lab_timeline.h`). How to run it and what a
pass means: LAB.md, "Longitudinal simulation".

- `cases/dev.yaml` (30): tune on these.
- `cases/heldout.yaml` (19): check a change after tuning. Its failures were
  read while diagnosing the first formation fixes, so it is no longer
  untouched; `archivist-longitudinal-confirm` is the unseen check.

Every expected answer was written by hand from the timeline, never from what
Archivist stored. Changing an event changes the dataset hash, so earlier
records stop comparing with new ones.

```sh
archivist-lab longitudinal --split dev
archivist-lab longitudinal --split heldout --check-privacy
archivist-lab longitudinal --formation adaptive --url http://127.0.0.1:8091/v1 --model llama3.2-3b
archivist-lab run lab/experiments/longitudinal-real-local-d120.yaml   # real-model answers on day 120
```
