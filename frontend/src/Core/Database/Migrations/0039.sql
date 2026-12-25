-- Wiki relations name what they mean (Knowledge/KNOWLEDGE.md, "Aliases and
-- relations"). relation_type stays the coarse kind retrieval follows
-- (depends-on, part-of, ...); predicate is the wording a person or the
-- generator chose for it, such as "implements", "controls" or "supplied by".
-- NULL for relations recorded before this version.
ALTER TABLE knowledge_relations ADD COLUMN predicate TEXT
  CHECK (predicate IS NULL OR (length(predicate) BETWEEN 1 AND 40));
