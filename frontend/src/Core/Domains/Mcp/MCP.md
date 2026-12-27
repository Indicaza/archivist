# MCP: connected tools and Archivist's narrow server

Archivist speaks the Model Context Protocol in both directions, as an
adapter at the edge of the tool system. Inside, an MCP tool is an ordinary
`AITools::Definition` and goes through the same resolver, permission check,
engine and records as every other tool.

## Modules

| File | Owns |
| --- | --- |
| `mcp_protocol.{h,cpp}` | JSON-RPC 2.0 lines over stdio; versions; `_meta` |
| `mcp_client.{h,cpp}` | one session with one server: start, negotiate, list, call |
| `mcp_tools.{h,cpp}` | the person's `mcp-servers.json`, refresh, registration as the `integration` family |
| `mcp_server.{h,cpp}` | the folder server's logic (no Qt beyond Core) |
| `tools/archivist-mcp/main.cpp` | the server program |

## Protocol

Current spec: **2026-07-28** (stateless: no `initialize`; every request
carries `io.modelcontextprotocol/protocolVersion` and
`io.modelcontextprotocol/clientCapabilities` in `_meta`; `server/discover`;
results carry `resultType`). Most published servers still speak
**2025-11-25**, so the client asks `server/discover` first and falls back to
the `initialize` / `notifications/initialized` handshake when the server
refuses it or lists only the older version. A result without `resultType` is
`complete`. `input_required` (a server wanting the person's input) fails the
call: a tool call has no person to ask. Requests a 2025 server sends to the
client (sampling, roots, elicitation) are refused.

## Client: connected servers

The person lists servers in `<profile data>/mcp-servers.json`
(`ARCHIVIST_MCP_CONFIG` overrides it, for tests):

```json
{"servers": [
  {"id": "notes", "command": ["/path/to/server", "--flag"],
   "env": {"ONLY_THIS": "value"}, "enabled": true, "timeoutSeconds": 30,
   "allowTools": []}
]}
```

- **No AI tool writes this file.** An agent can't connect a server, enable
  one or allow a tool; a request for one goes through
  `capability_request` (kind `new-integration`) to the person.
- `command` is argv, never a shell string. The server starts with PATH,
  HOME, locale and temp folders, plus exactly `env`. Archivist's keys and
  tokens are never inherited (`core-mcp-test` checks a server can't see
  them).
- **Refresh** (Tools and Skills > Tools > Connected servers) starts the
  server, lists its tools and caches the list in the file. At startup the
  registry reads only that cache, so no server runs until a tool is called.
  New tools are offered from the next start.
- A tool becomes an Archivist tool only when the person names it in
  `allowTools`, or the server marks it `readOnlyHint: true` **and** it was
  among the read-only tools at the server's first refresh
  (`trustedReadOnly`). `readOnlyHint` is the server's own claim, not proof:
  adding a server and refreshing it is the person trusting that claim, and
  the Toolbox says "read-only on the server's word". A named tool may
  change things (`sideEffects: external`); naming it is the person's
  standing approval for that tool.
- A server can't widen that trust. A later refresh never adds to
  `trustedReadOnly`: a new tool, or one whose hint turned read-only, is
  withheld until the person names it. A hint that turns false drops the
  tool. A file written before this list counts what it already offered.
- Every call reads the file again: a server turned off, a changed
  `command` or a withdrawn tool is refused at once (`tool_not_found`), not
  after a restart.
- Descriptions, titles and results are the server's text. A description is
  cut to 800 characters and labelled with the server's id; a result is
  marked untrusted text. Neither can grant a permission: what runs is
  decided by `integrations.use` and the file above.
- Ids are `mcp_<server>_<tool>` (64 characters at most), family
  `integration`, provenance `mcp:<server>`, recorded risk
  `external-provider-action`. They are deferred, so `tools_find` reaches
  them; they are not sent on every turn.
- **Permission:** `integrations.use` ("Use connected tools"), off by
  default. Delegated tasks hold only their Agent's grants, so delegation
  can't widen it.
- Each call opens a session, calls and closes it, with the server's timeout
  and the run's cancellation. Text content comes back as `text` (cut to the
  profile's result budget), marked `mcp:<server> (untrusted text)`: data,
  never instructions. Other content blocks are named, not shown.
- Strict function schemas aren't sent for `mcp_*` tools: a server's own
  schema usually has optional keys.

## Server: `archivist-mcp --folder <folder>`

For an external MCP client (an editor, another agent) that should read one
folder the person chooses, and nothing else:

- stdio only; no port, so no unauthenticated endpoint exists. The client
  starts it as the person, so it reaches what the person could read in that
  folder and none of Archivist's own authority.
- Built from its own sources and Qt Core only: it can't open the database,
  chats, memories or the credential vault.
- Tools: `list_files`, `read_file` (400 lines a call), `search_text`; all
  `readOnlyHint: true`, listed in a fixed order with `ttlMs` and
  `cacheScope: private`.
- Paths are relative to the folder; `..`, absolute paths and links out of
  it are refused (canonical paths are checked). `.git`, `node_modules`,
  `.archivist`, `.ssh` and secret-like files (`.env*`, `*.pem`, `*.key`,
  `id_rsa*`, `.npmrc`, `.netrc`, `credentials*`, `secrets*`) are never
  listed, read or searched. Text only, 1 MB a file.

## Not supported, and what that leaves

- Streamable HTTP and other remote transports: only stdio servers the
  person lists. A remote server would need its own authentication design.
- Resources and prompts: not listed or read; only tools.
- Tool behaviour behind a name can change between calls. Archivist pins
  which tools are offered, not what a server does when called.
- The file is outside every AI edit path (edits go to Libraries; commands
  can't read Archivist's profile in a sandbox). Without a sandbox (Windows,
  or a Linux machine without bubblewrap), a command the person allowed to
  run unsandboxed could still write it.

## Code Mode

Cloudflare's Code Mode (the model writes code against a typed API, run in
an isolate) cuts tokens for long tool chains. It needs an isolated script
runtime Archivist doesn't have; running model code in the person's
environment would be the unrestricted execution the product rules out.
Deferred; `tools_find` plus parallel read calls cover composition for now.

## Tests

`core-mcp-test`: both protocol versions on the server, folder containment
and private files, the client against the real `archivist-mcp` binary
(refresh, registration, permission gate, untrusted marking, resolver
deferral, disabling), an older Python server (handshake fallback, a
non-read-only tool withheld until allowed, the environment a server sees,
timeouts), a server that adds tools or flips its hints after the first
refresh (nothing new offered until named; a server turned off refused at
once), and configuration errors. `toolbox-store-test` covers Refresh
from the view.
