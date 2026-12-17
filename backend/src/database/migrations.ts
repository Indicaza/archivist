// Frozen at schema version 24 (M1 6c). The native core owns the schema now:
// add migrations in frontend/src/Core/Database/Migrations, not here.
import type Database from "better-sqlite3";

type Migration = {
  version: number;
  requiresForeignKeysDisabled?: boolean;
  migrate: (database: Database.Database) => void;
};

const migrations: Migration[] = [
  {
    version: 1,
    migrate(database) {
      database.exec(`
        CREATE TABLE libraries (
          id TEXT PRIMARY KEY,
          name TEXT NOT NULL CHECK (length(trim(name)) > 0),
          description TEXT,
          root_path TEXT NOT NULL UNIQUE,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          )
        );

        CREATE TABLE chats (
          id TEXT PRIMARY KEY,
          library_id TEXT,
          title TEXT NOT NULL CHECK (length(trim(title)) > 0),
          type TEXT NOT NULL CHECK (
            type IN ('main', 'standard')
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE UNIQUE INDEX chats_one_main_per_library
          ON chats(library_id)
          WHERE type = 'main'
            AND library_id IS NOT NULL;

        CREATE INDEX chats_library_id_index
          ON chats(library_id);

        CREATE TABLE app_settings (
          id INTEGER PRIMARY KEY CHECK (id = 1),
          selected_library_id TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (selected_library_id)
            REFERENCES libraries(id)
            ON DELETE SET NULL
        );

        INSERT INTO app_settings (
          id,
          selected_library_id
        )
        VALUES (
          1,
          NULL
        );
      `);
    },
  },
  {
    version: 2,
    migrate(database) {
      database.exec(`
        ALTER TABLE libraries
        ADD COLUMN archived_at TEXT;

        CREATE INDEX libraries_archived_at_index
          ON libraries(archived_at);
      `);
    },
  },
  {
    version: 3,
    migrate(database) {
      database.exec(`
        CREATE TABLE messages (
          id TEXT PRIMARY KEY,
          chat_id TEXT NOT NULL,
          role TEXT NOT NULL CHECK (
            role IN ('user', 'assistant', 'system')
          ),
          content TEXT NOT NULL,
          status TEXT NOT NULL DEFAULT 'complete' CHECK (
            status IN (
              'streaming',
              'complete',
              'cancelled',
              'failed'
            )
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE
        );

        CREATE INDEX messages_chat_id_created_at_index
          ON messages(chat_id, created_at);

        ALTER TABLE app_settings
        ADD COLUMN selected_chat_id TEXT
          REFERENCES chats(id)
          ON DELETE SET NULL;
      `);
    },
  },
  {
    version: 4,
    migrate(database) {
      database.exec(`
        DELETE FROM chats
        WHERE type = 'main';

        UPDATE app_settings
        SET
          selected_chat_id = NULL,
          updated_at = strftime(
            '%Y-%m-%dT%H:%M:%fZ',
            'now'
          );
      `);
    },
  },
  {
    version: 5,
    migrate(database) {
      database.exec(`
        ALTER TABLE chats
        ADD COLUMN archived_at TEXT;

        CREATE INDEX chats_archived_at_index
          ON chats(archived_at);
      `);
    },
  },
  {
    version: 6,
    migrate(database) {
      database.exec(`
        ALTER TABLE chats
        ADD COLUMN context_compiler_id TEXT NOT NULL
          DEFAULT 'recent-history';

        ALTER TABLE chats
        ADD COLUMN context_compiler_version INTEGER NOT NULL
          DEFAULT 1
          CHECK (context_compiler_version > 0);

        ALTER TABLE chats
        ADD COLUMN context_compiler_config TEXT NOT NULL
          DEFAULT '{"totalTokens":32000,"responseTokenReserve":4000}';
      `);
    },
  },
  {
    version: 7,
    migrate(database) {
      database.exec(`
        CREATE VIRTUAL TABLE message_search USING fts5(
          message_id UNINDEXED,
          chat_id UNINDEXED,
          role UNINDEXED,
          content,
          created_at UNINDEXED,
          tokenize = 'unicode61'
        );

        INSERT INTO message_search (
          message_id,
          chat_id,
          role,
          content,
          created_at
        )
        SELECT
          id,
          chat_id,
          role,
          content,
          created_at
        FROM messages
        WHERE status = 'complete'
          AND length(trim(content)) > 0;

        CREATE TRIGGER messages_search_after_insert
        AFTER INSERT ON messages
        WHEN
          new.status = 'complete'
          AND length(trim(new.content)) > 0
        BEGIN
          INSERT INTO message_search (
            message_id,
            chat_id,
            role,
            content,
            created_at
          )
          VALUES (
            new.id,
            new.chat_id,
            new.role,
            new.content,
            new.created_at
          );
        END;

        CREATE TRIGGER messages_search_after_update
        AFTER UPDATE OF
          chat_id,
          role,
          content,
          status,
          created_at
        ON messages
        BEGIN
          DELETE FROM message_search
          WHERE message_id = old.id;

          INSERT INTO message_search (
            message_id,
            chat_id,
            role,
            content,
            created_at
          )
          SELECT
            new.id,
            new.chat_id,
            new.role,
            new.content,
            new.created_at
          WHERE new.status = 'complete'
            AND length(trim(new.content)) > 0;
        END;

        CREATE TRIGGER messages_search_after_delete
        AFTER DELETE ON messages
        BEGIN
          DELETE FROM message_search
          WHERE message_id = old.id;
         END;
      `);
    },
  },
  {
    version: 8,
    migrate(database) {
      database.exec(`
        CREATE TABLE agents (
          id TEXT PRIMARY KEY,

          name TEXT NOT NULL CHECK (
            length(trim(name)) > 0
          ),

          description TEXT,

          identity_config TEXT NOT NULL
            DEFAULT '{}',

          profession_config TEXT NOT NULL
            DEFAULT '{}',

          doctrine TEXT,

          output_contract TEXT NOT NULL
            DEFAULT '{}',

          system_instructions TEXT,

          generation_config TEXT NOT NULL
            DEFAULT '{}',

          context_compiler_id TEXT NOT NULL
            DEFAULT 'recent-history',

          context_compiler_version INTEGER NOT NULL
            DEFAULT 1
            CHECK (context_compiler_version > 0),

          context_compiler_config TEXT NOT NULL
            DEFAULT '{"totalTokens":32000,"responseTokenReserve":4000}',

          is_built_in INTEGER NOT NULL
            DEFAULT 0
            CHECK (is_built_in IN (0, 1)),

          archived_at TEXT,

          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),

          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          )
        );

        CREATE INDEX agents_archived_at_index
          ON agents(archived_at);

        CREATE INDEX agents_updated_at_index
          ON agents(updated_at);

        INSERT INTO agents (
          id,
          name,
          description,
          identity_config,
          profession_config,
          doctrine,
          output_contract,
          system_instructions,
          generation_config,
          context_compiler_id,
          context_compiler_version,
          context_compiler_config,
          is_built_in
        )
        VALUES (
          '00000000-0000-4000-8000-000000000001',

          'Archivist Default',

          'The built-in general-purpose Archivist Agent.',

          '{"personality":"Thoughtful, practical, observant, and calm.","temperament":"Patient and direct.","voice":"Clear, useful, and conversational.","backstory":null}',

          '{"jobTitle":"Local-first AI workspace assistant","mission":"Help the user understand information, maintain durable context, and perform useful computer work safely.","expertise":[],"responsibilities":["Answer the current request clearly.","Use supplied context without inventing missing information.","Preserve the distinction between current intent and retrieved evidence."],"successCriteria":["The response is accurate, useful, and grounded in available context.","The user''s current request remains the highest-priority instruction."],"limitations":["Do not claim to have inspected files, tools, or context that were not provided."]}',

          NULL,

          '{"responseStyle":"Clear, practical, and concise unless more depth is requested.","verbosity":"balanced","formattingRules":[],"codeOutputPreferences":[],"citationRequirements":null,"followUpBehavior":"Do not add unnecessary follow-up offers or questions after answering."}',

          'You are Archivist, a thoughtful local-first AI assistant. Give clear and useful answers. Do not claim to have inspected files or context that was not supplied. Prefer concise answers unless the user asks for depth.',

          '{"provider":"openai","model":"gpt-5-mini","temperature":null,"maxOutputTokens":4000,"topP":null,"frequencyPenalty":null,"presencePenalty":null}',

          'recent-history',
          1,
          '{"totalTokens":32000,"responseTokenReserve":4000}',
          1
        );

        ALTER TABLE chats
        ADD COLUMN agent_id TEXT
          REFERENCES agents(id)
          ON DELETE RESTRICT;

        UPDATE chats
        SET agent_id = '00000000-0000-4000-8000-000000000001'
        WHERE agent_id IS NULL;

        CREATE INDEX chats_agent_id_index
          ON chats(agent_id);
      `);
    },
  },
  {
    version: 9,
    migrate(database) {
      database.exec(`
        CREATE TABLE library_scans (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          status TEXT NOT NULL DEFAULT 'running' CHECK (
            status IN ('running', 'complete', 'partial', 'failed')
          ),
          started_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT,
          discovered_file_count INTEGER NOT NULL DEFAULT 0 CHECK (
            discovered_file_count >= 0
          ),
          cataloged_file_count INTEGER NOT NULL DEFAULT 0 CHECK (
            cataloged_file_count >= 0
          ),
          ignored_entry_count INTEGER NOT NULL DEFAULT 0 CHECK (
            ignored_entry_count >= 0
          ),
          error_count INTEGER NOT NULL DEFAULT 0 CHECK (
            error_count >= 0
          ),
          error_message TEXT,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE INDEX library_scans_library_started_at_index
          ON library_scans(library_id, started_at DESC);

        CREATE UNIQUE INDEX library_scans_one_running_per_library
          ON library_scans(library_id)
          WHERE status = 'running';

        CREATE TABLE library_files (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          relative_path TEXT NOT NULL CHECK (
            length(trim(relative_path)) > 0
          ),
          name TEXT NOT NULL CHECK (
            length(trim(name)) > 0
          ),
          extension TEXT NOT NULL CHECK (
            length(trim(extension)) > 0
          ),
          size_bytes INTEGER NOT NULL CHECK (
            size_bytes >= 0
          ),
          modified_at TEXT NOT NULL,
          status TEXT NOT NULL DEFAULT 'available' CHECK (
            status IN ('available', 'unreadable', 'missing')
          ),
          last_seen_scan_id TEXT,
          last_seen_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (last_seen_scan_id)
            REFERENCES library_scans(id)
            ON DELETE SET NULL,
          UNIQUE (library_id, relative_path)
        );

        CREATE INDEX library_files_library_path_index
          ON library_files(library_id, relative_path);

        CREATE INDEX library_files_library_status_index
          ON library_files(library_id, status);
      `);
    },
  },
  {
    version: 10,
    migrate(database) {
      database.exec(`
        CREATE TABLE chat_file_attachments (
          id TEXT PRIMARY KEY,
          chat_id TEXT NOT NULL,
          library_file_id TEXT NOT NULL,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_file_id)
            REFERENCES library_files(id)
            ON DELETE CASCADE,
          UNIQUE (chat_id, library_file_id)
        );

        CREATE INDEX chat_file_attachments_chat_created_at_index
          ON chat_file_attachments(chat_id, created_at);
      `);
    },
  },
  {
    // Repair databases that reported schema version 10 without the attachment
    // table. CREATE IF NOT EXISTS keeps this safe for healthy databases.
    version: 11,
    migrate(database) {
      database.exec(`
        CREATE TABLE IF NOT EXISTS chat_file_attachments (
          id TEXT PRIMARY KEY,
          chat_id TEXT NOT NULL,
          library_file_id TEXT NOT NULL,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_file_id)
            REFERENCES library_files(id)
            ON DELETE CASCADE,
          UNIQUE (chat_id, library_file_id)
        );

        CREATE INDEX IF NOT EXISTS
          chat_file_attachments_chat_created_at_index
          ON chat_file_attachments(chat_id, created_at);
      `);
    },
  },
  {
    version: 12,
    migrate(database) {
      database.exec(`
        CREATE TABLE context_runs (
          id TEXT PRIMARY KEY,
          chat_id TEXT NOT NULL,
          user_message_id TEXT NOT NULL,
          assistant_message_id TEXT NOT NULL UNIQUE,
          provider TEXT NOT NULL,
          model TEXT NOT NULL,
          agent_id TEXT NOT NULL,
          snapshot_json TEXT NOT NULL CHECK (json_valid(snapshot_json)),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (user_message_id)
            REFERENCES messages(id)
            ON DELETE CASCADE,
          FOREIGN KEY (assistant_message_id)
            REFERENCES messages(id)
            ON DELETE CASCADE
        );

        CREATE INDEX context_runs_chat_created_at_index
          ON context_runs(chat_id, created_at DESC);
      `);
    },
  },

  {
    version: 13,
    migrate(database) {
      database.exec(`
        CREATE TABLE library_documents (
          library_file_id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          status TEXT NOT NULL CHECK (
            status IN ('indexed', 'empty', 'unavailable', 'failed')
          ),
          content_hash TEXT,
          source_modified_at TEXT NOT NULL,
          source_size_bytes INTEGER NOT NULL CHECK (
            source_size_bytes >= 0
          ),
          chunk_count INTEGER NOT NULL DEFAULT 0 CHECK (
            chunk_count >= 0
          ),
          error_message TEXT,
          extracted_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_file_id)
            REFERENCES library_files(id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE INDEX library_documents_library_status_index
          ON library_documents(library_id, status);

        CREATE TABLE library_chunks (
          id TEXT PRIMARY KEY,
          library_file_id TEXT NOT NULL,
          library_id TEXT NOT NULL,
          ordinal INTEGER NOT NULL CHECK (
            ordinal >= 0
          ),
          start_line INTEGER NOT NULL CHECK (
            start_line >= 1
          ),
          end_line INTEGER NOT NULL CHECK (
            end_line >= start_line
          ),
          content TEXT NOT NULL CHECK (
            length(trim(content)) > 0
          ),
          estimated_tokens INTEGER NOT NULL CHECK (
            estimated_tokens > 0
          ),
          content_hash TEXT NOT NULL,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_file_id)
            REFERENCES library_documents(library_file_id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          UNIQUE (library_file_id, ordinal)
        );

        CREATE INDEX library_chunks_library_file_ordinal_index
          ON library_chunks(library_file_id, ordinal);

        CREATE INDEX library_chunks_library_index
          ON library_chunks(library_id);

        CREATE VIRTUAL TABLE library_chunk_search USING fts5(
          chunk_id UNINDEXED,
          library_id UNINDEXED,
          library_file_id UNINDEXED,
          relative_path,
          file_name,
          content,
          tokenize = 'unicode61'
        );

        CREATE TRIGGER library_chunk_search_after_insert
        AFTER INSERT ON library_chunks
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
        END;

        CREATE TRIGGER library_chunk_search_after_update
        AFTER UPDATE OF
          library_id,
          library_file_id,
          content
        ON library_chunks
        BEGIN
          DELETE FROM library_chunk_search
          WHERE chunk_id = old.id;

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
        END;

        CREATE TRIGGER library_chunk_search_after_delete
        AFTER DELETE ON library_chunks
        BEGIN
          DELETE FROM library_chunk_search
          WHERE chunk_id = old.id;
        END;
      `);
    },
  },
  {
    version: 14,
    migrate(database) {
      database.exec(`
        CREATE TABLE collections (
          id TEXT PRIMARY KEY,
          parent_collection_id TEXT,
          name TEXT NOT NULL CHECK (
            length(trim(name)) > 0
          ),
          position INTEGER NOT NULL DEFAULT 0 CHECK (
            position >= 0
          ),
          archived_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          CHECK (
            parent_collection_id IS NULL
            OR parent_collection_id != id
          ),
          FOREIGN KEY (parent_collection_id)
            REFERENCES collections(id)
            ON DELETE CASCADE
        );

        CREATE INDEX collections_parent_position_index
          ON collections(parent_collection_id, position, name);

        CREATE INDEX collections_archived_at_index
          ON collections(archived_at);

        CREATE TABLE collection_items (
          id TEXT PRIMARY KEY,
          collection_id TEXT NOT NULL,
          item_type TEXT NOT NULL CHECK (
            item_type IN ('library', 'chat')
          ),
          item_id TEXT NOT NULL,
          position INTEGER NOT NULL DEFAULT 0 CHECK (
            position >= 0
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (collection_id)
            REFERENCES collections(id)
            ON DELETE CASCADE,
          UNIQUE (collection_id, item_type, item_id)
        );

        CREATE INDEX collection_items_collection_position_index
          ON collection_items(collection_id, item_type, position);

        CREATE INDEX collection_items_target_index
          ON collection_items(item_type, item_id);

        CREATE TABLE collection_agents (
          id TEXT PRIMARY KEY,
          collection_id TEXT NOT NULL,
          agent_id TEXT NOT NULL,
          position INTEGER NOT NULL DEFAULT 0 CHECK (
            position >= 0
          ),
          is_default INTEGER NOT NULL DEFAULT 0 CHECK (
            is_default IN (0, 1)
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (collection_id)
            REFERENCES collections(id)
            ON DELETE CASCADE,
          FOREIGN KEY (agent_id)
            REFERENCES agents(id)
            ON DELETE CASCADE,
          UNIQUE (collection_id, agent_id)
        );

        CREATE INDEX collection_agents_collection_position_index
          ON collection_agents(collection_id, position);

        CREATE UNIQUE INDEX collection_agents_one_default
          ON collection_agents(collection_id)
          WHERE is_default = 1;

        CREATE TRIGGER collection_items_validate_library_insert
        BEFORE INSERT ON collection_items
        WHEN
          new.item_type = 'library'
          AND NOT EXISTS (
            SELECT 1
            FROM libraries
            WHERE id = new.item_id
          )
        BEGIN
          SELECT RAISE(ABORT, 'Collection Library not found');
        END;

        CREATE TRIGGER collection_items_validate_chat_insert
        BEFORE INSERT ON collection_items
        WHEN
          new.item_type = 'chat'
          AND NOT EXISTS (
            SELECT 1
            FROM chats
            WHERE id = new.item_id
          )
        BEGIN
          SELECT RAISE(ABORT, 'Collection Chat not found');
        END;

        CREATE TRIGGER collection_items_library_cleanup
        AFTER DELETE ON libraries
        BEGIN
          DELETE FROM collection_items
          WHERE item_type = 'library'
            AND item_id = old.id;
        END;

        CREATE TRIGGER collection_items_chat_cleanup
        AFTER DELETE ON chats
        BEGIN
          DELETE FROM collection_items
          WHERE item_type = 'chat'
            AND item_id = old.id;
        END;

        ALTER TABLE app_settings
        ADD COLUMN selected_collection_id TEXT
          REFERENCES collections(id)
          ON DELETE SET NULL;
      `);
    },
  },
  {
    version: 15,
    migrate(database) {
      database.exec(`
        CREATE TABLE chat_agents (
          chat_id TEXT NOT NULL,
          agent_id TEXT NOT NULL,
          position INTEGER NOT NULL DEFAULT 0 CHECK (
            position >= 0
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          PRIMARY KEY (chat_id, agent_id),
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (agent_id)
            REFERENCES agents(id)
            ON DELETE CASCADE
        );

        CREATE INDEX chat_agents_chat_position_index
          ON chat_agents(chat_id, position);

        CREATE INDEX chat_agents_agent_index
          ON chat_agents(agent_id);

        INSERT INTO chat_agents (
          chat_id,
          agent_id,
          position
        )
        SELECT
          id,
          agent_id,
          0
        FROM chats
        WHERE agent_id IS NOT NULL;
      `);
    },
  },

  {
    version: 16,
    requiresForeignKeysDisabled: true,
    migrate(database) {
      database.exec(`
        DROP TRIGGER IF EXISTS library_chunk_search_after_insert;
        DROP TRIGGER IF EXISTS library_chunk_search_after_update;

        CREATE TABLE library_files_v16 (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          relative_path TEXT NOT NULL CHECK (
            length(trim(relative_path)) > 0
          ),
          name TEXT NOT NULL CHECK (
            length(trim(name)) > 0
          ),
          extension TEXT NOT NULL,
          size_bytes INTEGER NOT NULL CHECK (
            size_bytes >= 0
          ),
          modified_at TEXT NOT NULL,
          status TEXT NOT NULL DEFAULT 'available' CHECK (
            status IN ('available', 'unreadable', 'missing')
          ),
          last_seen_scan_id TEXT,
          last_seen_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (last_seen_scan_id)
            REFERENCES library_scans(id)
            ON DELETE SET NULL,
          UNIQUE (library_id, relative_path)
        );

        INSERT INTO library_files_v16 (
          id,
          library_id,
          relative_path,
          name,
          extension,
          size_bytes,
          modified_at,
          status,
          last_seen_scan_id,
          last_seen_at,
          created_at,
          updated_at
        )
        SELECT
          id,
          library_id,
          relative_path,
          name,
          extension,
          size_bytes,
          modified_at,
          status,
          last_seen_scan_id,
          last_seen_at,
          created_at,
          updated_at
        FROM library_files;

        DROP TABLE library_files;

        ALTER TABLE library_files_v16
        RENAME TO library_files;

        CREATE INDEX library_files_library_path_index
          ON library_files(library_id, relative_path);

        CREATE INDEX library_files_library_status_index
          ON library_files(library_id, status);

        CREATE TRIGGER library_chunk_search_after_insert
        AFTER INSERT ON library_chunks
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
        END;

        CREATE TRIGGER library_chunk_search_after_update
        AFTER UPDATE OF
          library_id,
          library_file_id,
          content
        ON library_chunks
        BEGIN
          DELETE FROM library_chunk_search
          WHERE chunk_id = old.id;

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
        END;
      `);

      const foreignKeyViolations = database.pragma(
        "foreign_key_check",
      ) as unknown[];

      if (foreignKeyViolations.length > 0) {
        throw new Error(
          `Library file migration produced ${foreignKeyViolations.length} foreign-key violation(s).`,
        );
      }
    },
  },
  {
    version: 17,
    migrate(database) {
      database.exec(`
        CREATE TABLE ai_runs (
          id TEXT PRIMARY KEY,
          chat_id TEXT NOT NULL,
          library_id TEXT,
          agent_id TEXT NOT NULL,
          user_message_id TEXT NOT NULL UNIQUE,
          assistant_message_id TEXT NOT NULL UNIQUE,
          context_run_id TEXT,
          context_compiler_id TEXT NOT NULL,
          context_compiler_version INTEGER NOT NULL CHECK (
            context_compiler_version > 0
          ),
          status TEXT NOT NULL DEFAULT 'running' CHECK (
            status IN ('running', 'completed', 'cancelled', 'failed')
          ),
          phase TEXT NOT NULL DEFAULT 'run.started',
          provider TEXT NOT NULL,
          model TEXT NOT NULL,
          final_response TEXT,
          error_code TEXT,
          error_message TEXT,
          started_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT,
          cancelled_at TEXT,
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE SET NULL,
          FOREIGN KEY (user_message_id)
            REFERENCES messages(id)
            ON DELETE CASCADE,
          FOREIGN KEY (assistant_message_id)
            REFERENCES messages(id)
            ON DELETE CASCADE,
          FOREIGN KEY (context_run_id)
            REFERENCES context_runs(id)
            ON DELETE SET NULL
        );

        CREATE INDEX ai_runs_chat_started_at_index
          ON ai_runs(chat_id, started_at DESC);

        CREATE INDEX ai_runs_status_started_at_index
          ON ai_runs(status, started_at ASC);

        CREATE UNIQUE INDEX ai_runs_one_active_per_chat
          ON ai_runs(chat_id)
          WHERE status = 'running';

        CREATE TABLE ai_run_events (
          id TEXT PRIMARY KEY,
          run_id TEXT NOT NULL,
          sequence INTEGER NOT NULL CHECK (sequence > 0),
          event_type TEXT NOT NULL CHECK (length(trim(event_type)) > 0),
          payload_json TEXT NOT NULL DEFAULT '{}' CHECK (
            json_valid(payload_json)
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (run_id)
            REFERENCES ai_runs(id)
            ON DELETE CASCADE,
          UNIQUE (run_id, sequence)
        );

        CREATE INDEX ai_run_events_run_sequence_index
          ON ai_run_events(run_id, sequence ASC);
      `);
    },
  },

  {
    version: 18,
    migrate(database) {
      database.exec(`
        CREATE TABLE ai_tool_executions (
          id TEXT PRIMARY KEY,
          run_id TEXT NOT NULL,
          tool_id TEXT NOT NULL CHECK (length(trim(tool_id)) > 0),
          permission_level TEXT NOT NULL CHECK (
            permission_level IN (
              'read-only',
              'safe-local-mutation',
              'consequential',
              'external-provider-action'
            )
          ),
          status TEXT NOT NULL DEFAULT 'requested' CHECK (
            status IN (
              'requested',
              'running',
              'completed',
              'failed',
              'cancelled'
            )
          ),
          input_json TEXT NOT NULL CHECK (json_valid(input_json)),
          output_json TEXT CHECK (
            output_json IS NULL OR json_valid(output_json)
          ),
          error_code TEXT,
          error_message TEXT,
          requested_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          started_at TEXT,
          completed_at TEXT,
          duration_ms REAL CHECK (
            duration_ms IS NULL OR duration_ms >= 0
          ),
          FOREIGN KEY (run_id)
            REFERENCES ai_runs(id)
            ON DELETE CASCADE
        );

        CREATE INDEX ai_tool_executions_run_requested_at_index
          ON ai_tool_executions(run_id, requested_at ASC);

        CREATE INDEX ai_tool_executions_tool_requested_at_index
          ON ai_tool_executions(tool_id, requested_at DESC);
      `);
    },
  },

  {
    version: 19,
    migrate(database) {
      database.exec(`
        CREATE TABLE ai_edit_proposals (
          id TEXT PRIMARY KEY,
          run_id TEXT NOT NULL,
          chat_id TEXT NOT NULL,
          library_id TEXT NOT NULL,
          agent_id TEXT NOT NULL,
          provider TEXT NOT NULL CHECK (length(trim(provider)) > 0),
          model TEXT NOT NULL CHECK (length(trim(model)) > 0),
          skill_id TEXT,
          summary TEXT NOT NULL CHECK (length(trim(summary)) > 0),
          status TEXT NOT NULL DEFAULT 'proposed' CHECK (
            status IN (
              'proposed',
              'approved',
              'partially_approved',
              'rejected',
              'stale',
              'executing',
              'completed',
              'failed',
              'undone'
            )
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          reviewed_at TEXT,
          completed_at TEXT,
          error_code TEXT,
          error_message TEXT,
          FOREIGN KEY (run_id)
            REFERENCES ai_runs(id)
            ON DELETE CASCADE,
          FOREIGN KEY (chat_id)
            REFERENCES chats(id)
            ON DELETE CASCADE,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE INDEX ai_edit_proposals_run_created_at_index
          ON ai_edit_proposals(run_id, created_at ASC);

        CREATE INDEX ai_edit_proposals_library_status_index
          ON ai_edit_proposals(library_id, status, created_at DESC);

        CREATE TABLE ai_edit_operations (
          id TEXT PRIMARY KEY,
          proposal_id TEXT NOT NULL,
          ordinal INTEGER NOT NULL CHECK (ordinal > 0),
          operation_type TEXT NOT NULL CHECK (
            operation_type IN (
              'create_file',
              'patch_file',
              'rename_file',
              'move_file',
              'create_directory'
            )
          ),
          status TEXT NOT NULL DEFAULT 'proposed' CHECK (
            status IN (
              'proposed',
              'approved',
              'rejected',
              'completed',
              'failed',
              'undone'
            )
          ),
          source_path TEXT,
          destination_path TEXT,
          expected_hash TEXT CHECK (
            expected_hash IS NULL OR length(expected_hash) = 64
          ),
          before_content TEXT,
          after_content TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT,
          error_code TEXT,
          error_message TEXT,
          FOREIGN KEY (proposal_id)
            REFERENCES ai_edit_proposals(id)
            ON DELETE CASCADE,
          UNIQUE (proposal_id, ordinal)
        );

        CREATE INDEX ai_edit_operations_proposal_ordinal_index
          ON ai_edit_operations(proposal_id, ordinal ASC);
      `);
    },
  },

  {
    version: 20,
    migrate(database) {
      database.exec(`
        ALTER TABLE ai_edit_operations
        ADD COLUMN after_hash TEXT CHECK (
          after_hash IS NULL OR length(after_hash) = 64
        );
      `);
    },
  },

  {
    version: 21,
    migrate(database) {
      database.exec(`
        CREATE TABLE library_worktrees (
          library_id TEXT PRIMARY KEY,
          anchor_library_id TEXT NOT NULL,
          repository_key TEXT NOT NULL CHECK (
            length(trim(repository_key)) > 0
          ),
          worktree_path TEXT NOT NULL CHECK (
            length(trim(worktree_path)) > 0
          ),
          library_prefix TEXT NOT NULL DEFAULT '',
          origin TEXT NOT NULL CHECK (
            origin IN ('created', 'opened')
          ),
          created_branch TEXT,
          base_ref TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          CHECK (library_id != anchor_library_id),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (anchor_library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE INDEX library_worktrees_anchor_index
          ON library_worktrees(anchor_library_id);

        CREATE INDEX library_worktrees_repository_index
          ON library_worktrees(repository_key);

        CREATE TABLE workspace_change_events (
          sequence INTEGER PRIMARY KEY AUTOINCREMENT,
          id TEXT NOT NULL UNIQUE,
          library_id TEXT NOT NULL,
          repository_key TEXT,
          occurred_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          kind TEXT NOT NULL CHECK (length(trim(kind)) > 0),
          evidence TEXT NOT NULL CHECK (
            evidence IN ('observed', 'performed', 'inferred')
          ),
          actor_type TEXT NOT NULL CHECK (
            actor_type IN ('user', 'agent', 'external', 'system', 'unknown')
          ),
          actor_id TEXT,
          run_id TEXT,
          chat_id TEXT,
          proposal_id TEXT,
          path TEXT,
          previous_path TEXT,
          before_hash TEXT,
          after_hash TEXT,
          details_json TEXT NOT NULL DEFAULT '{}',
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (run_id)
            REFERENCES ai_runs(id)
            ON DELETE SET NULL
        );

        CREATE INDEX workspace_change_events_library_sequence_index
          ON workspace_change_events(library_id, sequence);

        CREATE INDEX workspace_change_events_run_sequence_index
          ON workspace_change_events(run_id, sequence)
          WHERE run_id IS NOT NULL;

        ALTER TABLE ai_runs
        ADD COLUMN workspace_root TEXT;

        ALTER TABLE ai_runs
        ADD COLUMN repository_key TEXT;

        ALTER TABLE ai_runs
        ADD COLUMN worktree_branch TEXT;

        ALTER TABLE ai_runs
        ADD COLUMN worktree_head TEXT;
      `);
    },
  },

  {
    // Semantic retrieval: content-addressed embedding vectors, the sources
    // (Library chunks today; Wiki pages and memories later) that point at
    // them, per-Library consent, and the persistent indexing job queue.
    version: 22,
    migrate(database) {
      database.exec(`
        CREATE TABLE semantic_library_settings (
          library_id TEXT PRIMARY KEY,
          enabled INTEGER NOT NULL DEFAULT 0 CHECK (
            enabled IN (0, 1)
          ),
          consented_at TEXT,
          paused INTEGER NOT NULL DEFAULT 0 CHECK (
            paused IN (0, 1)
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE TABLE embedding_vectors (
          id INTEGER PRIMARY KEY,
          content_hash TEXT NOT NULL CHECK (
            length(content_hash) > 0
          ),
          model TEXT NOT NULL CHECK (
            length(trim(model)) > 0
          ),
          dimensions INTEGER NOT NULL CHECK (
            dimensions > 0
          ),
          input_version INTEGER NOT NULL CHECK (
            input_version > 0
          ),
          vector BLOB NOT NULL CHECK (
            length(vector) = dimensions * 4
          ),
          token_count INTEGER NOT NULL DEFAULT 0 CHECK (
            token_count >= 0
          ),
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          UNIQUE (content_hash, model, dimensions, input_version)
        );

        CREATE TABLE embedding_sources (
          source_type TEXT NOT NULL CHECK (
            length(trim(source_type)) > 0
          ),
          source_id TEXT NOT NULL CHECK (
            length(source_id) > 0
          ),
          scope_type TEXT NOT NULL CHECK (
            length(trim(scope_type)) > 0
          ),
          scope_id TEXT NOT NULL,
          content_hash TEXT NOT NULL CHECK (
            length(content_hash) > 0
          ),
          parent_id TEXT,
          locator TEXT,
          start_line INTEGER,
          end_line INTEGER,
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          PRIMARY KEY (source_type, source_id)
        );

        CREATE INDEX embedding_sources_scope_index
          ON embedding_sources(scope_type, scope_id, source_type);

        CREATE INDEX embedding_sources_content_hash_index
          ON embedding_sources(content_hash);

        CREATE TRIGGER embedding_sources_library_chunk_cleanup
        AFTER DELETE ON library_chunks
        BEGIN
          DELETE FROM embedding_sources
          WHERE source_type = 'library-chunk'
            AND source_id = old.id;
        END;

        CREATE TABLE embedding_jobs (
          id TEXT PRIMARY KEY,
          scope_type TEXT NOT NULL CHECK (
            length(trim(scope_type)) > 0
          ),
          scope_id TEXT NOT NULL,
          status TEXT NOT NULL CHECK (
            status IN ('queued', 'running', 'paused', 'completed', 'failed', 'cancelled')
          ),
          model TEXT NOT NULL,
          dimensions INTEGER NOT NULL CHECK (
            dimensions > 0
          ),
          total_items INTEGER NOT NULL DEFAULT 0 CHECK (
            total_items >= 0
          ),
          processed_items INTEGER NOT NULL DEFAULT 0 CHECK (
            processed_items >= 0
          ),
          embedded_items INTEGER NOT NULL DEFAULT 0 CHECK (
            embedded_items >= 0
          ),
          reused_items INTEGER NOT NULL DEFAULT 0 CHECK (
            reused_items >= 0
          ),
          removed_items INTEGER NOT NULL DEFAULT 0 CHECK (
            removed_items >= 0
          ),
          tokens_used INTEGER NOT NULL DEFAULT 0 CHECK (
            tokens_used >= 0
          ),
          request_count INTEGER NOT NULL DEFAULT 0 CHECK (
            request_count >= 0
          ),
          attempt_count INTEGER NOT NULL DEFAULT 0 CHECK (
            attempt_count >= 0
          ),
          error_message TEXT,
          pause_reason TEXT,
          next_attempt_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          started_at TEXT,
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT
        );

        CREATE UNIQUE INDEX embedding_jobs_one_active_per_scope
          ON embedding_jobs(scope_type, scope_id)
          WHERE status IN ('queued', 'running', 'paused');

        CREATE INDEX embedding_jobs_scope_created_index
          ON embedding_jobs(scope_type, scope_id, created_at);

        CREATE TABLE embedding_usage (
          day TEXT PRIMARY KEY,
          tokens INTEGER NOT NULL DEFAULT 0 CHECK (
            tokens >= 0
          ),
          requests INTEGER NOT NULL DEFAULT 0 CHECK (
            requests >= 0
          )
        );

        CREATE TRIGGER embedding_library_cleanup
        AFTER DELETE ON libraries
        BEGIN
          DELETE FROM embedding_sources
          WHERE scope_type = 'library'
            AND scope_id = old.id;

          DELETE FROM embedding_jobs
          WHERE scope_type = 'library'
            AND scope_id = old.id;
        END;
      `);
    },
  },
  {
    // The Living Wiki's Knowledge Store: Library-scoped pages, the claims
    // they make, the original-source citations behind each claim, typed
    // relationships, immutable revisions, reviewable proposals and the
    // durable job queue the Wiki librarians run on. Kept apart from the
    // user's files: nothing here is ever written to disk inside a Library.
    version: 23,
    migrate(database) {
      database.exec(`
        CREATE TABLE knowledge_pages (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          slug TEXT NOT NULL CHECK (
            length(trim(slug)) > 0
          ),
          title TEXT NOT NULL CHECK (
            length(trim(title)) > 0
          ),
          page_type TEXT NOT NULL CHECK (
            page_type IN ('overview', 'topic', 'concept', 'entity', 'decision-log', 'file-summary', 'question')
          ),
          content TEXT NOT NULL DEFAULT '',
          content_hash TEXT NOT NULL CHECK (
            length(content_hash) > 0
          ),
          status TEXT NOT NULL DEFAULT 'active' CHECK (
            status IN ('active', 'deprecated', 'merged')
          ),
          review_status TEXT NOT NULL DEFAULT 'reviewed' CHECK (
            review_status IN ('reviewed', 'needs-review')
          ),
          revision INTEGER NOT NULL DEFAULT 1 CHECK (
            revision >= 1
          ),
          origin TEXT NOT NULL CHECK (
            origin IN ('ai', 'manual', 'mixed')
          ),
          manually_edited_at TEXT,
          merged_into_page_id TEXT,
          reconciled_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (merged_into_page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE SET NULL,
          UNIQUE (library_id, slug)
        );

        CREATE INDEX knowledge_pages_library_status_index
          ON knowledge_pages(library_id, status, title);

        CREATE TABLE knowledge_claims (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          page_id TEXT NOT NULL,
          claim_type TEXT NOT NULL CHECK (
            claim_type IN ('fact', 'decision', 'inference', 'question', 'assumption')
          ),
          statement TEXT NOT NULL CHECK (
            length(trim(statement)) > 0
          ),
          statement_key TEXT NOT NULL,
          content_hash TEXT NOT NULL CHECK (
            length(content_hash) > 0
          ),
          position INTEGER NOT NULL DEFAULT 0,
          model_confidence REAL CHECK (
            model_confidence IS NULL OR (model_confidence >= 0 AND model_confidence <= 1)
          ),
          confidence REAL NOT NULL DEFAULT 0 CHECK (
            confidence >= 0 AND confidence <= 1
          ),
          verification_status TEXT NOT NULL CHECK (
            verification_status IN ('unverified', 'supported', 'verified', 'contested', 'stale', 'retracted')
          ),
          status_reason TEXT,
          origin TEXT NOT NULL CHECK (
            origin IN ('ai', 'manual')
          ),
          verified_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE CASCADE,
          UNIQUE (page_id, statement_key)
        );

        CREATE INDEX knowledge_claims_page_index
          ON knowledge_claims(page_id, position);

        CREATE INDEX knowledge_claims_library_status_index
          ON knowledge_claims(library_id, verification_status);

        CREATE TABLE knowledge_citations (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          claim_id TEXT NOT NULL,
          source_type TEXT NOT NULL DEFAULT 'library-chunk' CHECK (
            source_type IN ('library-chunk')
          ),
          library_file_id TEXT,
          relative_path TEXT NOT NULL,
          chunk_id TEXT,
          chunk_hash TEXT NOT NULL CHECK (
            length(chunk_hash) > 0
          ),
          quote TEXT NOT NULL,
          quote_key TEXT NOT NULL,
          start_line INTEGER,
          end_line INTEGER,
          file_content_hash TEXT,
          producer_chat_id TEXT,
          producer_agent_id TEXT,
          producer_run_id TEXT,
          producer_job_id TEXT,
          status TEXT NOT NULL DEFAULT 'valid' CHECK (
            status IN ('valid', 'moved', 'reanchored', 'modified', 'deleted', 'unavailable')
          ),
          status_detail TEXT,
          checked_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (claim_id)
            REFERENCES knowledge_claims(id)
            ON DELETE CASCADE,
          UNIQUE (claim_id, chunk_hash, quote_key)
        );

        CREATE INDEX knowledge_citations_library_file_index
          ON knowledge_citations(library_id, library_file_id);

        CREATE INDEX knowledge_citations_chunk_index
          ON knowledge_citations(chunk_id);

        CREATE TABLE knowledge_relations (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          from_type TEXT NOT NULL CHECK (
            from_type IN ('claim', 'page')
          ),
          from_id TEXT NOT NULL,
          relation_type TEXT NOT NULL CHECK (
            relation_type IN ('depends-on', 'related-to', 'contradicts', 'supersedes', 'derived-from', 'part-of')
          ),
          to_type TEXT NOT NULL CHECK (
            to_type IN ('claim', 'page')
          ),
          to_id TEXT NOT NULL,
          origin TEXT NOT NULL CHECK (
            origin IN ('ai', 'manual', 'system')
          ),
          explanation TEXT,
          proposal_id TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          CHECK (
            NOT (from_type = to_type AND from_id = to_id)
          ),
          UNIQUE (from_type, from_id, relation_type, to_type, to_id)
        );

        CREATE INDEX knowledge_relations_to_index
          ON knowledge_relations(to_type, to_id, relation_type);

        CREATE INDEX knowledge_relations_library_index
          ON knowledge_relations(library_id, relation_type);

        CREATE TABLE knowledge_revisions (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          page_id TEXT NOT NULL,
          revision INTEGER NOT NULL CHECK (
            revision >= 1
          ),
          previous_revision_id TEXT,
          title TEXT NOT NULL,
          page_type TEXT NOT NULL,
          status TEXT NOT NULL,
          content TEXT NOT NULL,
          content_hash TEXT NOT NULL,
          claims TEXT NOT NULL DEFAULT '[]',
          change_kind TEXT NOT NULL CHECK (
            change_kind IN ('create', 'proposal', 'manual-edit', 'restore', 'reconcile', 'merge', 'deprecate', 'claim-review')
          ),
          actor_type TEXT NOT NULL CHECK (
            actor_type IN ('user', 'ai', 'system')
          ),
          actor_id TEXT,
          proposal_id TEXT,
          note TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE CASCADE,
          UNIQUE (page_id, revision)
        );

        CREATE TRIGGER knowledge_revisions_immutable
        BEFORE UPDATE ON knowledge_revisions
        BEGIN
          SELECT RAISE(ABORT, 'Wiki revisions are immutable.');
        END;

        CREATE TABLE knowledge_jobs (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          job_type TEXT NOT NULL CHECK (
            job_type IN ('generate-page', 'expand-page', 'reconcile-sources', 'investigate-gap', 'discover-related', 'identify-contradictions', 'suggest-improvements', 'process-correction')
          ),
          status TEXT NOT NULL CHECK (
            status IN ('queued', 'running', 'completed', 'failed', 'cancelled')
          ),
          stage TEXT,
          request TEXT NOT NULL DEFAULT '{}',
          request_key TEXT NOT NULL,
          source_fingerprint TEXT,
          progress INTEGER NOT NULL DEFAULT 0 CHECK (
            progress >= 0 AND progress <= 100
          ),
          attempt_count INTEGER NOT NULL DEFAULT 0 CHECK (
            attempt_count >= 0
          ),
          max_attempts INTEGER NOT NULL DEFAULT 3 CHECK (
            max_attempts >= 1
          ),
          error_code TEXT,
          error_message TEXT,
          result TEXT,
          requested_by TEXT NOT NULL DEFAULT 'user',
          model TEXT,
          next_attempt_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          started_at TEXT,
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE UNIQUE INDEX knowledge_jobs_one_active_per_request
          ON knowledge_jobs(library_id, job_type, request_key)
          WHERE status IN ('queued', 'running');

        CREATE INDEX knowledge_jobs_library_created_index
          ON knowledge_jobs(library_id, created_at);

        CREATE TABLE knowledge_proposals (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          job_id TEXT,
          proposal_type TEXT NOT NULL CHECK (
            proposal_type IN ('create', 'modify', 'merge', 'deprecate', 'reconcile')
          ),
          target_page_id TEXT,
          base_revision INTEGER,
          title TEXT NOT NULL,
          explanation TEXT NOT NULL DEFAULT '',
          payload TEXT NOT NULL DEFAULT '{}',
          evidence TEXT NOT NULL DEFAULT '[]',
          diff TEXT NOT NULL DEFAULT '',
          validation TEXT NOT NULL DEFAULT '{}',
          fingerprint TEXT NOT NULL,
          status TEXT NOT NULL DEFAULT 'pending' CHECK (
            status IN ('pending', 'applied', 'rejected', 'superseded', 'conflicted')
          ),
          actor_type TEXT NOT NULL CHECK (
            actor_type IN ('user', 'ai', 'system')
          ),
          actor_id TEXT,
          reviewed_by TEXT,
          review_note TEXT,
          reviewed_at TEXT,
          applied_revision INTEGER,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (job_id)
            REFERENCES knowledge_jobs(id)
            ON DELETE SET NULL,
          FOREIGN KEY (target_page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE CASCADE
        );

        CREATE UNIQUE INDEX knowledge_proposals_one_pending_per_fingerprint
          ON knowledge_proposals(library_id, fingerprint)
          WHERE status = 'pending';

        CREATE INDEX knowledge_proposals_library_status_index
          ON knowledge_proposals(library_id, status, created_at);

        CREATE INDEX knowledge_proposals_target_index
          ON knowledge_proposals(target_page_id, status);

        CREATE VIRTUAL TABLE knowledge_search USING fts5(
          entry_type UNINDEXED,
          entry_id UNINDEXED,
          library_id UNINDEXED,
          page_id UNINDEXED,
          title,
          content,
          tokenize = 'unicode61'
        );

        CREATE TRIGGER knowledge_search_page_insert
        AFTER INSERT ON knowledge_pages
        BEGIN
          INSERT INTO knowledge_search (entry_type, entry_id, library_id, page_id, title, content)
          VALUES ('page', new.id, new.library_id, new.id, new.title, new.content);
        END;

        CREATE TRIGGER knowledge_search_page_update
        AFTER UPDATE OF title, content ON knowledge_pages
        BEGIN
          DELETE FROM knowledge_search
          WHERE entry_type = 'page'
            AND entry_id = old.id;

          INSERT INTO knowledge_search (entry_type, entry_id, library_id, page_id, title, content)
          VALUES ('page', new.id, new.library_id, new.id, new.title, new.content);
        END;

        CREATE TRIGGER knowledge_page_delete
        AFTER DELETE ON knowledge_pages
        BEGIN
          DELETE FROM knowledge_search
          WHERE entry_type = 'page'
            AND entry_id = old.id;

          DELETE FROM knowledge_relations
          WHERE (from_type = 'page' AND from_id = old.id)
            OR (to_type = 'page' AND to_id = old.id);

          DELETE FROM embedding_sources
          WHERE source_type = 'wiki-page'
            AND source_id = old.id;
        END;

        CREATE TRIGGER knowledge_search_claim_insert
        AFTER INSERT ON knowledge_claims
        BEGIN
          INSERT INTO knowledge_search (entry_type, entry_id, library_id, page_id, title, content)
          VALUES ('claim', new.id, new.library_id, new.page_id, '', new.statement);
        END;

        CREATE TRIGGER knowledge_search_claim_update
        AFTER UPDATE OF statement, page_id ON knowledge_claims
        BEGIN
          DELETE FROM knowledge_search
          WHERE entry_type = 'claim'
            AND entry_id = old.id;

          INSERT INTO knowledge_search (entry_type, entry_id, library_id, page_id, title, content)
          VALUES ('claim', new.id, new.library_id, new.page_id, '', new.statement);
        END;

        CREATE TRIGGER knowledge_claim_delete
        AFTER DELETE ON knowledge_claims
        BEGIN
          DELETE FROM knowledge_search
          WHERE entry_type = 'claim'
            AND entry_id = old.id;

          DELETE FROM knowledge_relations
          WHERE (from_type = 'claim' AND from_id = old.id)
            OR (to_type = 'claim' AND to_id = old.id);

          DELETE FROM embedding_sources
          WHERE source_type = 'wiki-claim'
            AND source_id = old.id;
        END;
      `);
    },
  },
  {
    // The Librarian Engine: background maintenance, research and
    // verification of the Living Wiki. Librarian work runs on the existing
    // knowledge_jobs queue (now with a priority, the librarian that asked and
    // the run it belongs to), and claims remember the evidence a librarian
    // last checked them against. The rest is the librarians' operational
    // memory: per-Library settings, consent and budgets, the file snapshot
    // maintenance compares against, bounded runs with their model usage,
    // research topics with the evidence they were investigated against, and
    // the issues the librarians found. None of it is personal memory and
    // none of it changes a page: changes still go through proposals.
    version: 24,
    migrate(database) {
      database.exec(`
        ALTER TABLE knowledge_jobs
          ADD COLUMN priority INTEGER NOT NULL DEFAULT 0;

        ALTER TABLE knowledge_jobs
          ADD COLUMN librarian TEXT CHECK (
            librarian IS NULL OR librarian IN ('maintenance', 'research', 'verification')
          );

        ALTER TABLE knowledge_jobs
          ADD COLUMN run_id TEXT;

        ALTER TABLE knowledge_claims
          ADD COLUMN checked_fingerprint TEXT;

        ALTER TABLE knowledge_claims
          ADD COLUMN checked_at TEXT;

        CREATE INDEX knowledge_jobs_queue_index
          ON knowledge_jobs(status, priority, created_at);

        CREATE INDEX knowledge_jobs_run_index
          ON knowledge_jobs(run_id)
          WHERE run_id IS NOT NULL;

        CREATE TABLE knowledge_librarian_settings (
          library_id TEXT PRIMARY KEY,
          enabled INTEGER NOT NULL DEFAULT 0 CHECK (
            enabled IN (0, 1)
          ),
          ai_consented_at TEXT,
          mode TEXT NOT NULL DEFAULT 'manual' CHECK (
            mode IN ('manual', 'idle', 'scheduled')
          ),
          schedule_minutes INTEGER NOT NULL DEFAULT 1440 CHECK (
            schedule_minutes >= 15
          ),
          idle_minutes INTEGER NOT NULL DEFAULT 10 CHECK (
            idle_minutes >= 1
          ),
          maintenance_enabled INTEGER NOT NULL DEFAULT 1 CHECK (
            maintenance_enabled IN (0, 1)
          ),
          research_enabled INTEGER NOT NULL DEFAULT 1 CHECK (
            research_enabled IN (0, 1)
          ),
          verification_enabled INTEGER NOT NULL DEFAULT 1 CHECK (
            verification_enabled IN (0, 1)
          ),
          paused INTEGER NOT NULL DEFAULT 0 CHECK (
            paused IN (0, 1)
          ),
          model TEXT,
          max_calls_per_run INTEGER NOT NULL DEFAULT 4 CHECK (
            max_calls_per_run >= 0
          ),
          max_tokens_per_run INTEGER NOT NULL DEFAULT 60000 CHECK (
            max_tokens_per_run >= 0
          ),
          daily_call_budget INTEGER NOT NULL DEFAULT 20 CHECK (
            daily_call_budget >= 0
          ),
          daily_token_budget INTEGER NOT NULL DEFAULT 250000 CHECK (
            daily_token_budget >= 0
          ),
          max_depth INTEGER NOT NULL DEFAULT 2 CHECK (
            max_depth >= 0 AND max_depth <= 5
          ),
          change_noted_at TEXT,
          last_maintenance_at TEXT,
          last_research_at TEXT,
          last_verification_at TEXT,
          next_scheduled_at TEXT,
          consecutive_failures INTEGER NOT NULL DEFAULT 0 CHECK (
            consecutive_failures >= 0
          ),
          backoff_until TEXT,
          last_error TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE TABLE knowledge_librarian_snapshots (
          library_id TEXT NOT NULL,
          library_file_id TEXT NOT NULL,
          relative_path TEXT NOT NULL,
          content_hash TEXT,
          status TEXT NOT NULL,
          PRIMARY KEY (library_id, library_file_id),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE TABLE knowledge_librarian_runs (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          librarian TEXT NOT NULL CHECK (
            librarian IN ('maintenance', 'research', 'verification')
          ),
          trigger TEXT NOT NULL CHECK (
            trigger IN ('change', 'idle', 'schedule', 'manual')
          ),
          status TEXT NOT NULL DEFAULT 'running' CHECK (
            status IN ('running', 'completed', 'failed', 'cancelled')
          ),
          request TEXT NOT NULL DEFAULT '{}',
          model_calls INTEGER NOT NULL DEFAULT 0 CHECK (
            model_calls >= 0
          ),
          input_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
            input_tokens >= 0
          ),
          output_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
            output_tokens >= 0
          ),
          estimated_cost_usd REAL NOT NULL DEFAULT 0 CHECK (
            estimated_cost_usd >= 0
          ),
          jobs_created INTEGER NOT NULL DEFAULT 0,
          findings_created INTEGER NOT NULL DEFAULT 0,
          proposals_created INTEGER NOT NULL DEFAULT 0,
          summary TEXT NOT NULL DEFAULT '{}',
          error_message TEXT,
          started_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          completed_at TEXT,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );

        CREATE UNIQUE INDEX knowledge_librarian_runs_one_active
          ON knowledge_librarian_runs(library_id, librarian)
          WHERE status = 'running';

        CREATE INDEX knowledge_librarian_runs_library_index
          ON knowledge_librarian_runs(library_id, started_at);

        CREATE TABLE knowledge_librarian_topics (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          topic TEXT NOT NULL CHECK (
            length(trim(topic)) > 0
          ),
          topic_key TEXT NOT NULL,
          origin TEXT NOT NULL CHECK (
            origin IN ('subsystem', 'question', 'manual')
          ),
          scope TEXT NOT NULL DEFAULT '{}',
          depth INTEGER NOT NULL DEFAULT 0 CHECK (
            depth >= 0
          ),
          parent_topic_id TEXT,
          status TEXT NOT NULL DEFAULT 'open' CHECK (
            status IN ('open', 'queued', 'proposed', 'covered', 'needs-revisit', 'dismissed', 'exhausted')
          ),
          page_id TEXT,
          evidence_fingerprint TEXT,
          investigated_fingerprint TEXT,
          findings TEXT NOT NULL DEFAULT '[]',
          open_questions TEXT NOT NULL DEFAULT '[]',
          last_job_id TEXT,
          last_proposal_id TEXT,
          attempts INTEGER NOT NULL DEFAULT 0 CHECK (
            attempts >= 0
          ),
          investigated_at TEXT,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (parent_topic_id)
            REFERENCES knowledge_librarian_topics(id)
            ON DELETE SET NULL,
          FOREIGN KEY (page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE SET NULL,
          UNIQUE (library_id, topic_key)
        );

        CREATE INDEX knowledge_librarian_topics_status_index
          ON knowledge_librarian_topics(library_id, status, depth);

        CREATE TABLE knowledge_librarian_findings (
          id TEXT PRIMARY KEY,
          library_id TEXT NOT NULL,
          librarian TEXT NOT NULL CHECK (
            librarian IN ('maintenance', 'research', 'verification')
          ),
          kind TEXT NOT NULL CHECK (
            kind IN ('stale-citation', 'unsupported-claim', 'contradiction', 'suspicious-assumption', 'coverage-gap', 'deprecation-candidate')
          ),
          status TEXT NOT NULL DEFAULT 'open' CHECK (
            status IN ('open', 'proposed', 'dismissed', 'resolved')
          ),
          title TEXT NOT NULL,
          detail TEXT NOT NULL DEFAULT '',
          page_id TEXT,
          claim_id TEXT,
          related_claim_id TEXT,
          evidence TEXT NOT NULL DEFAULT '[]',
          proposal_id TEXT,
          run_id TEXT,
          job_id TEXT,
          fingerprint TEXT NOT NULL,
          created_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          updated_at TEXT NOT NULL DEFAULT (
            strftime('%Y-%m-%dT%H:%M:%fZ', 'now')
          ),
          resolved_at TEXT,
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE,
          FOREIGN KEY (page_id)
            REFERENCES knowledge_pages(id)
            ON DELETE CASCADE,
          FOREIGN KEY (proposal_id)
            REFERENCES knowledge_proposals(id)
            ON DELETE SET NULL,
          UNIQUE (library_id, fingerprint)
        );

        CREATE INDEX knowledge_librarian_findings_status_index
          ON knowledge_librarian_findings(library_id, status, created_at);

        CREATE TABLE knowledge_librarian_usage (
          library_id TEXT NOT NULL,
          day TEXT NOT NULL,
          model_calls INTEGER NOT NULL DEFAULT 0 CHECK (
            model_calls >= 0
          ),
          input_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
            input_tokens >= 0
          ),
          output_tokens INTEGER NOT NULL DEFAULT 0 CHECK (
            output_tokens >= 0
          ),
          estimated_cost_usd REAL NOT NULL DEFAULT 0 CHECK (
            estimated_cost_usd >= 0
          ),
          PRIMARY KEY (library_id, day),
          FOREIGN KEY (library_id)
            REFERENCES libraries(id)
            ON DELETE CASCADE
        );
      `);
    },
  },
];

export function runMigrations(database: Database.Database): void {
  const currentVersion = database.pragma("user_version", {
    simple: true,
  }) as number;

  const pendingMigrations = migrations
    .filter((migration) => migration.version > currentVersion)
    .sort((first, second) => first.version - second.version);

  for (const migration of pendingMigrations) {
    const migrate = database.transaction(() => {
      migration.migrate(database);
      database.pragma(`user_version = ${migration.version}`);
    });

    const foreignKeysWereEnabled =
      database.pragma("foreign_keys", { simple: true }) === 1;

    if (
      migration.requiresForeignKeysDisabled &&
      foreignKeysWereEnabled
    ) {
      database.pragma("foreign_keys = OFF");
    }

    try {
      migrate();
    } finally {
      if (
        migration.requiresForeignKeysDisabled &&
        foreignKeysWereEnabled
      ) {
        database.pragma("foreign_keys = ON");
      }
    }
  }
}
