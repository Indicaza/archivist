# The old Express server

Archivist used to run an Express and TypeScript server in `backend/`. The native core replaced it (M1 sections 6 and 7), and its source was removed in M1 7d. This page says where to find it.

## Reading the old source

The source is in git history. The last commit that has it is `a06ac6c` (the end of M1 7c):

```
git show a06ac6c:backend/src/database/migrations.ts
git ls-tree -r --name-only a06ac6c backend/src
```

Many native files start with a comment such as "Native port of backend/src/api/agents/…". Those paths refer to that commit.

## What was removed

- `backend/src/` (127 files): routes, controllers, models, services, tools, the AI provider, retrieval, context compilers, terminals, language support and the migrations.
- `backend/package.json` and `backend/tsconfig.json`. The backend stopped being an npm workspace in M1 7c.
- `scripts/core-migrations.mjs`, which generated the core's migrations 1 to 24 from `backend/src/database/migrations.ts` and later only compared them.

## The final migration comparison

Before removal, in a disposable clone at `a06ac6c`, `(cd backend && npm install && npm run build) && node scripts/core-migrations.mjs --check` printed "The core's migrations 1 to 24 match the legacy backend." Migrations 1 to 24 in `frontend/src/Core/Database/Migrations` still name that script and that file on their first line. They are shipped migrations, so they stay as they are.

## What stays in `backend/`

- `backend/.env.example`. In a development build that uses `backend/data/archivist.db`, the app still reads the OpenAI base URL (not the key) from `backend/.env` (see "Which database the app opens" in [development.md](development.md)).
- Your ignored files: `backend/data/` (an older setup's database, terminals and runtime files) and `backend/.env`. Nothing removes them. Don't remove the `backend/` folder itself.
- Ignored build output from the old server, `backend/node_modules/` and `backend/dist/`, if you built it before. Nothing uses them now; you can delete those two folders.
