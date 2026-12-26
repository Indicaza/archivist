# Archivist longitudinal operations benchmark

Two months of single-record actions, replayed through the app's own code
(`timeline.yaml`; format in `frontend/src/Core/Domains/Lab/lab_timeline.h`):
forget one card, archive one card, correct, a fact forgotten across two
conversations, a typed personal memory asked for an on-device and an
off-device reply, a paused period, a late formation answer, re-indexing and
maintenance, with Agent, Hat and Library isolation.

Written in the corrective pass by the same author as the fixes it checks, so
it is a methodology check (does the simulation exercise what the Memory view
does?), not an independent confirmation.

```sh
archivist-lab longitudinal --dataset archivist-longitudinal-ops --check-privacy
```
