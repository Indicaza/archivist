# Ingest pipeline

Courier reads manifests in batches. MAX_BATCH_SIZE is 500 manifests per batch.

A failed batch is retried 4 times with exponential backoff that starts at 2 seconds.

After the fourth failure the batch moves to the dead-letter queue named harbor-dlq.

Batches larger than MAX_BATCH_SIZE are split before they reach Courier.
