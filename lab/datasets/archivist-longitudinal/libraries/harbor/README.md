# Harbor

Harbor is a sync service: devices push changes to the ingest service, which
writes them to the event store and fans them out through the queue.

## Components

- ingest service: accepts changes from devices
- event store: the durable log of every change
- queue: delivers changes to subscribers
