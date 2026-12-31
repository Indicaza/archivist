-- Keyword search rows are found by rowid when their chunk changes.
--
-- library_chunk_search is an FTS5 table whose chunk_id column is UNINDEXED,
-- so "DELETE ... WHERE chunk_id = old.id" read the whole table once per
-- deleted chunk. Re-indexing one file in a large profile held the write
-- lock for over a minute (Dec 31 2026). Each chunk now records the rowid of
-- its search row (search_rowid) and the triggers use it.
ALTER TABLE library_chunks ADD COLUMN search_rowid INTEGER;

DROP TRIGGER IF EXISTS library_chunk_search_after_insert;
DROP TRIGGER IF EXISTS library_chunk_search_after_update;
DROP TRIGGER IF EXISTS library_chunk_search_after_delete;
DROP TABLE IF EXISTS library_chunk_search;

CREATE VIRTUAL TABLE library_chunk_search USING fts5(
  chunk_id UNINDEXED,
  library_id UNINDEXED,
  library_file_id UNINDEXED,
  relative_path,
  file_name,
  content,
  tokenize = 'unicode61'
);

INSERT INTO library_chunk_search (
  rowid,
  chunk_id,
  library_id,
  library_file_id,
  relative_path,
  file_name,
  content
)
SELECT
  library_chunks.rowid,
  library_chunks.id,
  library_chunks.library_id,
  library_chunks.library_file_id,
  library_files.relative_path,
  library_files.name,
  library_chunks.content
FROM library_chunks
INNER JOIN library_files ON library_files.id = library_chunks.library_file_id;

UPDATE library_chunks
SET search_rowid = rowid
WHERE EXISTS (
  SELECT 1 FROM library_files WHERE library_files.id = library_chunks.library_file_id
);

CREATE TRIGGER library_chunk_search_after_insert
AFTER INSERT ON library_chunks
WHEN EXISTS (SELECT 1 FROM library_files WHERE library_files.id = new.library_file_id)
BEGIN
  INSERT INTO library_chunk_search (
    chunk_id,
    library_id,
    library_file_id,
    relative_path,
    file_name,
    content
  )
  SELECT
    new.id,
    new.library_id,
    new.library_file_id,
    library_files.relative_path,
    library_files.name,
    new.content
  FROM library_files
  WHERE library_files.id = new.library_file_id;

  UPDATE library_chunks
  SET search_rowid = last_insert_rowid()
  WHERE id = new.id;
END;

CREATE TRIGGER library_chunk_search_after_update
AFTER UPDATE OF
  library_id,
  library_file_id,
  content
ON library_chunks
BEGIN
  DELETE FROM library_chunk_search
  WHERE rowid = old.search_rowid;

  UPDATE library_chunks
  SET search_rowid = NULL
  WHERE id = new.id;

  INSERT INTO library_chunk_search (
    chunk_id,
    library_id,
    library_file_id,
    relative_path,
    file_name,
    content
  )
  SELECT
    new.id,
    new.library_id,
    new.library_file_id,
    library_files.relative_path,
    library_files.name,
    new.content
  FROM library_files
  WHERE library_files.id = new.library_file_id;

  UPDATE library_chunks
  SET search_rowid = last_insert_rowid()
  WHERE id = new.id
    AND EXISTS (SELECT 1 FROM library_files WHERE library_files.id = new.library_file_id);
END;

CREATE TRIGGER library_chunk_search_after_delete
AFTER DELETE ON library_chunks
BEGIN
  DELETE FROM library_chunk_search
  WHERE rowid = old.search_rowid;
END;
