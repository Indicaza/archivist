# Architecture overview

Harbor has three components.

Gatekeeper is the HTTP API. It authenticates carriers and validates each manifest against the schema.

Courier is the background worker. It pulls validated manifests from the queue, enriches them with port data and hands them on.

Ledger is the SQLite store. Every manifest Courier finishes is written to Ledger, which is the system of record.

A manifest always travels Gatekeeper, then Courier, then Ledger.
