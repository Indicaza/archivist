# API error codes

HB-4127: manifest checksum mismatch. The carrier sent a file whose SHA-256 doesn't match the declared checksum.

HB-4128: duplicate manifest. A manifest with the same carrier reference was already accepted.

HB-4129: unknown port code. The manifest names a UN/LOCODE Harbor doesn't know.

HB-5003: ledger write timeout. Ledger didn't confirm the write within 5 seconds.
