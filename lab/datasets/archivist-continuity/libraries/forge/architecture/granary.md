# Granary cache

Granary is Forge's artifact cache. It keys every cached artifact by the Hasher's digest of the artifact's inputs.
Entries are stored on local disk and, optionally, in a shared bucket.
