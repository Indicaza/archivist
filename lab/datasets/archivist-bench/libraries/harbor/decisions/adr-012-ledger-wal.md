# ADR 012: Write-ahead logging for Ledger

Status: accepted, 2026-03-14. Decided by Mira Okafor.

Ledger switches SQLite to WAL mode. Courier's writers were blocking Gatekeeper's audit reads during peak hours.

Checkpoints run every 1000 pages.
