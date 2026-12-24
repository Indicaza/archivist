# Runbook

If carriers report HB-5003, check Ledger's disk latency first, then the WAL size.

To pause ingest, scale Courier to zero replicas; Gatekeeper keeps accepting manifests into the queue.

The dead-letter queue harbor-dlq is drained by hand after the cause is fixed.
