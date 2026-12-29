# Architectural decisions

Write a short numbered record when a choice changes a durable contract, authority boundary, dependency direction or recovery path. Start with **Proposed**. A maintainer can mark it **Accepted** or **Rejected** with a reason. Mark a replaced decision **Superseded** and link its successor in both directions. Preserve earlier rationale. Record context, decision, rationale, consequences, reconsideration conditions and references. Keep ordinary implementation detail in the domain guide.

The first four records describe existing constraints from source and tests. The rationale explains their present value without attributing motives to earlier contributors.

1. [Native application and persistence](0001-native.md)
2. [Workspace views and resources](0002-workspace.md)
3. [Evidence and tool authority](0003-authority.md)
4. [Independent installation manager](0004-forge.md)
5. [Conversation, project and source scope](0005-chat-scope.md) — proposed
