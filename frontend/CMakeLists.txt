cmake_minimum_required(VERSION 3.24)

project(ArchivistQt VERSION 0.1.0 LANGUAGES CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT DEFINED QT_DEPLOY_USE_PATCHELF)
    find_program(QT_DEPLOY_PATCHELF_EXECUTABLE patchelf)
    if(QT_DEPLOY_PATCHELF_EXECUTABLE)
        set(QT_DEPLOY_USE_PATCHELF ON)
    endif()
endif()

# Svg: the icons are SVG files. Linking it is how Qt's deploy tools know to
# ship the qsvg image plugin with a package (forge/CMakeLists.txt does too).
find_package(Qt6 6.8 REQUIRED COMPONENTS Network Pdf Quick QuickControls2 QuickDialogs2 Svg WebChannel WebEngineQuick)

qt_standard_project_setup(REQUIRES 6.8)
qt_policy(SET QTP0004 NEW)

file(GLOB_RECURSE ARCHIVIST_ICON_ASSETS
    CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "qml/App/Icons/Assets/*.svg"
    "qml/App/Icons/Assets/*.json"
    "qml/App/Icons/Assets/*.ttf"
)

find_package(SQLite3 REQUIRED)

# In-process data layer that replaces the Node API one domain at a time.
qt_add_library(archivist-core STATIC
    src/Core/core_error.h
    src/Core/core_runtime.cpp
    src/Core/core_runtime.h
    src/Core/Database/core_database.cpp
    src/Core/Database/core_database.h
    src/Core/Database/sqlite_statement.cpp
    src/Core/Database/sqlite_statement.h
    src/Core/Domains/AppState/app_state_repository.cpp
    src/Core/Domains/AppState/app_state_repository.h
    src/Core/Domains/Agents/agent_behavior.cpp
    src/Core/Domains/Agents/agent_behavior.h
    src/Core/Domains/Agents/agent_commands.cpp
    src/Core/Domains/Agents/agent_commands.h
    src/Core/Domains/Agents/agent_draft_gateway.cpp
    src/Core/Domains/Agents/agent_draft_gateway.h
    src/Core/Domains/Agents/agent_defaults.h
    src/Core/Domains/Agents/agent_legacy.cpp
    src/Core/Domains/Agents/agent_legacy.h
    src/Core/Domains/Agents/agent_policy.cpp
    src/Core/Domains/Agents/agent_policy.h
    src/Core/Domains/Agents/agent_portable.cpp
    src/Core/Domains/Agents/agent_portable.h
    src/Core/Domains/Agents/agent_repository.cpp
    src/Core/Domains/Agents/agent_repository.h
    src/Core/Domains/Agents/agent_schemas.cpp
    src/Core/Domains/Agents/agent_schemas.h
    src/Core/Domains/Agents/agent_starters.cpp
    src/Core/Domains/Agents/agent_starters.h
    src/Core/Domains/Agents/context_compiler_catalog.cpp
    src/Core/Domains/Agents/agent_versions.cpp
    src/Core/Domains/Agents/agent_versions.h
    src/Core/Domains/Agents/context_compiler_catalog.h
    src/Core/Domains/Agents/hexaco_extension.cpp
    src/Core/Domains/Agents/hexaco_extension.h
    src/Core/Domains/Agents/personality_assets.cpp
    src/Core/Domains/Agents/personality_assets.h
    src/Core/Domains/Agents/personality_extensions.cpp
    src/Core/Domains/Agents/personality_extensions.h
    src/Core/Domains/Orchestration/agent_tasks.cpp
    src/Core/Domains/Orchestration/agent_tasks.h
    src/Core/Domains/Orchestration/harness_connections.cpp
    src/Core/Domains/Orchestration/harness_connections.h
    src/Core/Domains/Orchestration/harness_profile.cpp
    src/Core/Domains/Orchestration/harness_runs.cpp
    src/Core/Domains/Orchestration/harness_profile.h
    src/Core/Domains/Orchestration/harness_runs.h
    src/Core/Domains/Orchestration/harness_spec.cpp
    src/Core/Domains/Orchestration/harness_spec.h
    src/Core/Domains/Orchestration/task_contracts.cpp
    src/Core/Domains/Orchestration/task_contracts.h
    src/Core/Domains/Orchestration/task_executor.cpp
    src/Core/Domains/Orchestration/task_executor.h
    src/Core/Domains/Orchestration/task_lifecycle.cpp
    src/Core/Domains/Orchestration/task_lifecycle.h
    src/Core/Domains/Orchestration/task_model.cpp
    src/Core/Domains/Orchestration/task_model.h
    src/Core/Domains/Orchestration/task_pricing.cpp
    src/Core/Domains/Orchestration/task_pricing.h
    src/Core/Domains/Orchestration/task_prompt.cpp
    src/Core/Domains/Orchestration/task_prompt.h
    src/Core/Domains/Orchestration/task_runner.cpp
    src/Core/Domains/Orchestration/task_runner.h
    src/Core/Domains/Orchestration/task_service.cpp
    src/Core/Domains/Orchestration/task_service.h
    src/Core/Domains/Orchestration/agent_draft_tool.cpp
    src/Core/Domains/Orchestration/agent_draft_tool.h
    src/Core/Domains/Orchestration/task_tools.cpp
    src/Core/Domains/Orchestration/task_worktree_tools.cpp
    src/Core/Domains/Orchestration/task_worktree_tools.h
    src/Core/Domains/Orchestration/task_tools.h
    src/Core/Domains/Studio/studio_document.cpp
    src/Core/Domains/Studio/studio_document.h
    src/Core/Domains/Studio/studio_gateway.cpp
    src/Core/Domains/Studio/studio_gateway.h
    src/Core/Domains/Lab/lab_schema.cpp
    src/Core/Domains/Lab/lab_schema.h
    src/Core/Domains/Lab/lab_metrics.cpp
    src/Core/Domains/Lab/lab_metrics.h
    src/Core/Domains/Lab/lab_dataset.cpp
    src/Core/Domains/Lab/lab_dataset.h
    src/Core/Domains/Lab/lab_evaluators.cpp
    src/Core/Domains/Lab/lab_evaluators.h
    src/Core/Domains/Lab/lab_mock_models.cpp
    src/Core/Domains/Lab/lab_mock_models.h
    src/Core/Domains/Lab/lab_gateway.cpp
    src/Core/Domains/Lab/lab_gateway.h
    src/Core/Domains/Lab/lab_records.cpp
    src/Core/Domains/Lab/lab_records.h
    src/Core/Domains/Lab/lab_fixtures.cpp
    src/Core/Domains/Lab/lab_fixtures.h
    src/Core/Domains/Lab/lab_formation.cpp
    src/Core/Domains/Lab/lab_formation.h
    src/Core/Domains/Lab/lab_perf.cpp
    src/Core/Domains/Lab/lab_perf.h
    src/Core/Domains/Lab/lab_longitudinal.cpp
    src/Core/Domains/Lab/lab_longitudinal.h
    src/Core/Domains/Lab/lab_timeline.cpp
    src/Core/Domains/Lab/lab_timeline.h
    src/Core/Domains/Lab/lab_retrieval.cpp
    src/Core/Domains/Lab/lab_retrieval.h
    src/Core/Domains/Improvement/improvement_store.cpp
    src/Core/Domains/Improvement/improvement_store.h
    src/Core/Domains/Improvement/improvement_tools.cpp
    src/Core/Domains/Improvement/improvement_tools.h
    src/Core/Domains/Mcp/mcp_client.cpp
    src/Core/Domains/Mcp/mcp_client.h
    src/Core/Domains/Mcp/mcp_protocol.cpp
    src/Core/Domains/Mcp/mcp_protocol.h
    src/Core/Domains/Mcp/mcp_server.cpp
    src/Core/Domains/Mcp/mcp_server.h
    src/Core/Domains/Mcp/mcp_tools.cpp
    src/Core/Domains/Mcp/mcp_tools.h
    src/Core/Domains/Improvement/quartermaster.cpp
    src/Core/Domains/Improvement/quartermaster.h
    src/Core/Domains/Improvement/toolsmith.cpp
    src/Core/Domains/Improvement/toolsmith.h
    src/Core/Domains/Lab/lab_trial.cpp
    src/Core/Domains/Lab/lab_trial.h
    src/Core/Domains/Lab/lab_engine.cpp
    src/Core/Domains/Lab/lab_engine.h
    src/Core/Domains/Lab/lab_tools.cpp
    src/Core/Domains/Lab/lab_tools.h
    src/Core/Domains/Studio/studio_lab.cpp
    src/Core/Domains/Studio/studio_lab.h
    src/Core/Domains/Studio/studio_repository.cpp
    src/Core/Domains/Studio/studio_tools.cpp
    src/Core/Domains/Studio/studio_repository.h
    src/Core/Domains/Studio/studio_yaml.cpp
    src/Core/Domains/Studio/studio_yaml.h
    src/Core/Domains/Context/budget_ledger.cpp
    src/Core/Domains/Context/budget_ledger.h
    src/Core/Domains/Context/context_assembler.cpp
    src/Core/Domains/Context/context_assembler.h
    src/Core/Domains/Context/context_planner.cpp
    src/Core/Domains/Context/context_rerank.cpp
    src/Core/Domains/Context/context_rerank.h
    src/Core/Domains/Context/context_planner.h
    src/Core/Domains/Context/context_contracts.cpp
    src/Core/Domains/Context/context_contracts.h
    src/Core/Domains/Context/context_sources.cpp
    src/Core/Domains/Context/context_sources.h
    src/Core/Domains/Context/turn_files.cpp
    src/Core/Domains/Context/turn_files.h
    src/Core/Domains/Context/token_estimator.h
    src/Core/Domains/Retrieval/embedding_client.cpp
    src/Core/Domains/Retrieval/embedding_settings.cpp
    src/Core/Domains/Retrieval/embedding_settings.h
    src/Core/Domains/Retrieval/embedding_client.h
    src/Core/Domains/Retrieval/embedding_config.h
    src/Core/Domains/Retrieval/embedding_index.cpp
    src/Core/Domains/Retrieval/embedding_index.h
    src/Core/Domains/Preparation/preparation_service.cpp
    src/Core/Domains/Preparation/preparation_service.h
    src/Core/Domains/Preparation/preparation_store.cpp
    src/Core/Domains/Preparation/preparation_store.h
    src/Core/Domains/Spending/background_settings.cpp
    src/Core/Domains/Spending/background_settings.h
    src/Core/Domains/Spending/spending_ledger.cpp
    src/Core/Domains/Spending/spending_ledger.h
    src/Core/Domains/Spending/spending_pricing.cpp
    src/Core/Domains/Spending/spending_pricing.h
    src/Core/Domains/Retrieval/embedding_indexer.cpp
    src/Core/Domains/Retrieval/embedding_indexer.h
    src/Core/Domains/Retrieval/hybrid_retrieval.cpp
    src/Core/Domains/Retrieval/hybrid_retrieval.h
    src/Core/Domains/Retrieval/library_retrieval.cpp
    src/Core/Domains/Retrieval/library_search.cpp
    src/Core/Domains/Retrieval/library_retrieval.h
    src/Core/Domains/Retrieval/library_search.h
    src/Core/Domains/Retrieval/semantic_index_service.cpp
    src/Core/Domains/Retrieval/semantic_index_service.h
    src/Core/Domains/Retrieval/vector_codec.cpp
    src/Core/Domains/Retrieval/vector_codec.h
    src/Core/Domains/Retrieval/vector_store.cpp
    src/Core/Domains/Retrieval/vector_store.h
    src/Core/Domains/Knowledge/knowledge_generation.cpp
    src/Core/Domains/Knowledge/knowledge_generation.h
    src/Core/Domains/Knowledge/knowledge_jobs.cpp
    src/Core/Domains/Knowledge/knowledge_jobs.h
    src/Core/Domains/Knowledge/knowledge_jobs_librarian.cpp
    src/Core/Domains/Knowledge/knowledge_model.cpp
    src/Core/Domains/Knowledge/knowledge_model.h
    src/Core/Domains/Knowledge/knowledge_proposals.cpp
    src/Core/Domains/Knowledge/knowledge_proposals.h
    src/Core/Domains/Knowledge/knowledge_repository.cpp
    src/Core/Domains/Knowledge/knowledge_repository.h
    src/Core/Domains/Knowledge/knowledge_aliases.cpp
    src/Core/Domains/Knowledge/knowledge_aliases.h
    src/Core/Domains/Knowledge/knowledge_retrieval.cpp
    src/Core/Domains/Knowledge/knowledge_retrieval.h
    src/Core/Domains/Knowledge/knowledge_service.cpp
    src/Core/Domains/Knowledge/knowledge_service.h
    src/Core/Domains/Knowledge/knowledge_sources.cpp
    src/Core/Domains/Knowledge/knowledge_sources.h
    src/Core/Domains/Knowledge/knowledge_text.cpp
    src/Core/Domains/Knowledge/knowledge_text.h
    src/Core/Domains/Knowledge/knowledge_types.h
    src/Core/Domains/Knowledge/librarian_analysis.cpp
    src/Core/Domains/Knowledge/librarian_analysis.h
    src/Core/Domains/Knowledge/librarian_policy.cpp
    src/Core/Domains/Knowledge/librarian_policy.h
    src/Core/Domains/Knowledge/librarian_scheduler.cpp
    src/Core/Domains/Knowledge/librarian_scheduler.h
    src/Core/Domains/Knowledge/librarian_store.cpp
    src/Core/Domains/Knowledge/librarian_store.h
    src/Core/Domains/Knowledge/librarian_types.h
    src/Core/Domains/Composer/composer_state.cpp
    src/Core/Domains/Composer/composer_state.h
    src/Core/Domains/Chats/chat_actions.cpp
    src/Core/Domains/Chats/chat_actions.h
    src/Core/Domains/Chats/chat_drafts.cpp
    src/Core/Domains/Chats/chat_drafts.h
    src/Core/Domains/Chats/chat_repository.cpp
    src/Core/Domains/Chats/chat_repository.h
    src/Core/Domains/AI/ai_run_repository.cpp
    src/Core/Domains/AI/ai_run_work.cpp
    src/Core/Domains/AI/ai_run_repository.h
    src/Core/Domains/AI/ai_run_work.h
    src/Core/Domains/AI/context_compilers.cpp
    src/Core/Domains/AI/context_compilers.h
    src/Core/Domains/AI/chat_evidence.cpp
    src/Core/Domains/AI/chat_evidence.h
    src/Core/Domains/AI/edit_proposals.cpp
    src/Core/Domains/AI/edit_proposals.h
    src/Core/Domains/AI/ai_tools.cpp
    src/Core/Domains/AI/ai_tools.h
    src/Core/Domains/AI/ai_tools_catalog.cpp
    src/Core/Domains/AI/ai_tools_resolve.cpp
    src/Core/Domains/AI/ai_model_profiles.cpp
    src/Core/Domains/AI/ai_model_profiles.h
    src/Core/Domains/AI/ai_tools_definition.h
    src/Core/Domains/AI/ai_tools_input.cpp
    src/Core/Domains/AI/ai_tools_input.h
    src/Core/Domains/AI/ai_tools_mutation.cpp
    src/Core/Domains/AI/ai_tools_read.cpp
    src/Core/Domains/AI/ai_tools_read.h
    src/Core/Domains/AI/ai_tools_workspace.cpp
    src/Core/Domains/AI/ai_tools_help.cpp
    src/Core/Domains/AI/ai_tools_chats.cpp
    src/Core/Domains/AI/edit_file_system.cpp
    src/Core/Domains/AI/edit_file_system.h
    src/Core/Domains/AI/edit_transactions.cpp
    src/Core/Domains/AI/edit_transactions.h
    src/Core/Domains/AI/ai_provider.cpp
    src/Core/Domains/AI/ai_provider.h
    src/Core/Domains/AI/ai_runtime.cpp
    src/Core/Domains/AI/ai_runtime.h
    src/Core/Domains/AI/credential_check.cpp
    src/Core/Domains/Onboarding/onboarding.cpp
    src/Core/Domains/Onboarding/onboarding.h
    src/Core/Domains/Identity/account_identity.cpp
    src/Core/Domains/Identity/account_identity.h
    src/Core/Domains/Identity/auth_backend.cpp
    src/Core/Domains/Identity/auth_backend.h
    src/Core/Domains/Identity/auth_client.cpp
    src/Core/Domains/Identity/auth_client.h
    src/Core/Domains/Identity/auth_config.cpp
    src/Core/Domains/Identity/auth_config.h
    src/Core/Domains/Identity/local_profiles.cpp
    src/Core/Domains/Identity/local_profiles.h
    src/Core/Domains/Identity/oidc.cpp
    src/Core/Domains/Identity/oidc.h
    src/Core/Domains/UserIntelligence/user_context.cpp
    src/Core/Domains/UserIntelligence/user_context.h
    src/Core/Domains/UserIntelligence/user_hats.cpp
    src/Core/Domains/UserIntelligence/user_hats.h
    src/Core/Domains/UserIntelligence/user_learning.cpp
    src/Core/Domains/UserIntelligence/user_learning.h
    src/Core/Domains/UserIntelligence/user_observations.cpp
    src/Core/Domains/UserIntelligence/user_observations.h
    src/Core/Domains/Memory/memory_admission.cpp
    src/Core/Domains/Memory/memory_admission.h
    src/Core/Domains/Memory/memory_formation.cpp
    src/Core/Domains/Memory/memory_formation.h
    src/Core/Domains/Memory/memory_identity.cpp
    src/Core/Domains/Memory/memory_identity.h
    src/Core/Domains/Memory/memory_model_formation.cpp
    src/Core/Domains/Memory/memory_model_formation.h
    src/Core/Domains/Memory/memory_retrieval.cpp
    src/Core/Domains/Memory/memory_retrieval.h
    src/Core/Domains/Memory/memory_store.cpp
    src/Core/Domains/Memory/memory_store.h
    src/Core/Domains/Capabilities/capability_registry.cpp
    src/Core/Domains/Capabilities/capability_registry.h
    src/Core/Domains/Tutorials/lesson_composer.cpp
    src/Core/Domains/Tutorials/lesson_composer.h
    src/Core/Domains/Tutorials/tutorial_catalog.cpp
    src/Core/Domains/Tutorials/tutorial_catalog.h
    src/Core/Domains/AI/credential_check.h
    src/Core/Domains/AI/ai_settings.cpp
    src/Core/Domains/AI/ai_settings.h
    src/Core/Domains/AI/ai_key_check.cpp
    src/Core/Domains/AI/ai_key_check.h
    src/Core/Domains/Libraries/library_edit_inspection.cpp
    src/Core/Domains/Libraries/library_edit_inspection.h
    src/Core/Support/transactions.h
    src/Core/Domains/Ide/ide_http_error.h
    src/Core/Domains/Ide/web_socket_connection.cpp
    src/Core/Domains/Ide/web_socket_connection.h
    src/Core/Domains/Ide/terminal_process.h
    src/Core/Domains/Ide/terminal_sessions.cpp
    src/Core/Domains/Ide/terminal_sessions.h
    src/Core/Domains/Ide/language_support.cpp
    src/Core/Domains/Ide/language_support.h
    src/Core/Domains/Ide/ide_server.cpp
    src/Core/Domains/Ide/ide_server.h
    src/Core/Domains/Observatory/live_events.cpp
    src/Core/Domains/Observatory/live_events.h
    src/Core/Domains/Observatory/live_session.cpp
    src/Core/Domains/Observatory/live_session.h
    src/Core/Domains/Observatory/live_store.cpp
    src/Core/Domains/Observatory/live_store.h
    src/Core/Domains/Observatory/observatory_control.cpp
    src/Core/Domains/Observatory/observatory_control.h
    src/Core/Domains/Observatory/observatory_records.cpp
    src/Core/Domains/Observatory/observatory_records.h
    src/Core/Domains/Observatory/process_metrics.cpp
    src/Core/Domains/Observatory/process_metrics.h
    src/Core/Support/json_values.h
    src/Core/Domains/Collections/collection_repository.cpp
    src/Core/Domains/Collections/collection_repository.h
    src/Core/Domains/Libraries/library_file_operations.cpp
    src/Core/Domains/Libraries/library_file_operations.h
    src/Core/Domains/Libraries/library_file_policy.cpp
    src/Core/Domains/Libraries/library_file_policy.h
    src/Core/Domains/Libraries/library_file_repository.cpp
    src/Core/Domains/Libraries/library_file_repository.h
    src/Core/Domains/Libraries/library_files.cpp
    src/Core/Domains/Libraries/library_files.h
    src/Core/Domains/Libraries/library_repository.cpp
    src/Core/Domains/Libraries/library_repository.h
    src/Core/Domains/Libraries/library_text_chunker.cpp
    src/Core/Domains/Libraries/library_text_chunker.h
    src/Core/Domains/Models/model_catalog_cache.cpp
    src/Core/Domains/Models/model_catalog_cache.h
    src/Core/Domains/Models/model_prices.cpp
    src/Core/Domains/Models/model_prices.h
    src/Core/Domains/Models/model_retirements.cpp
    src/Core/Domains/Models/model_retirements.h
    src/Core/Domains/Themes/code_theme.cpp
    src/Core/Domains/Themes/code_theme.h
    src/Core/Domains/Themes/code_theme_library.cpp
    src/Core/Domains/Themes/code_theme_library.h
    src/Core/Domains/Worktrees/git_worktrees.cpp
    src/Core/Domains/Execution/command_diagnostics.cpp
    src/Core/Domains/Execution/command_diagnostics.h
    src/Core/Domains/Execution/command_jobs.cpp
    src/Core/Domains/Execution/command_jobs.h
    src/Core/Domains/Execution/command_sandbox.cpp
    src/Core/Domains/Execution/command_sandbox.h
    src/Core/Domains/Execution/execution_tools.cpp
    src/Core/Domains/Execution/execution_tools.h
    src/Core/Domains/Skills/skill_package.cpp
    src/Core/Domains/Skills/skill_package.h
    src/Core/Domains/Skills/skill_registry.cpp
    src/Core/Domains/Skills/skill_registry.h
    src/Core/Domains/Skills/skill_tools.cpp
    src/Core/Domains/Skills/skill_tools.h
    src/Core/Domains/Execution/project_commands.cpp
    src/Core/Domains/Execution/project_commands.h
    src/Core/Domains/Worktrees/git_worktrees.h
    src/Core/Domains/Worktrees/workspace_change_journal.cpp
    src/Core/Domains/Worktrees/workspace_change_journal.h
    src/Core/Domains/Worktrees/worktree_repository.cpp
    src/Core/Domains/Worktrees/worktree_repository.h
    src/Core/Domains/Workspace/workspace_types.h
    src/Core/Domains/Workspace/view_type_registry.cpp
    src/Core/Domains/Workspace/view_type_registry.h
    src/Core/Domains/Workspace/workspace_model.cpp
    src/Core/Domains/Workspace/workspace_model.h
    src/Core/Domains/Workspace/workspace_codec.cpp
    src/Core/Domains/Workspace/workspace_codec.h
    src/Core/Domains/Workspace/workspace_commands.cpp
    src/Core/Domains/Workspace/workspace_commands.h
    src/Core/Domains/Workspace/workspace_presets.cpp
    src/Core/Domains/Workspace/workspace_presets.h
    src/Core/Domains/Workspace/workspace_resources.cpp
    src/Core/Domains/Workspace/workspace_resources.h
    src/Core/Domains/Workspace/workspace_placement.cpp
    src/Core/Domains/Workspace/workspace_placement.h
    src/Core/Domains/Workspace/workspace_intents.cpp
    src/Core/Domains/Workspace/workspace_intents.h
    src/Core/Domains/Workspace/workspace_arrangements.cpp
    src/Core/Domains/Workspace/workspace_arrangements.h
    src/Core/Domains/Workspace/workspace_magnets.cpp
    src/Core/Domains/Workspace/workspace_magnets.h
    src/Core/Domains/Workspace/workspace_wells.cpp
    src/Core/Domains/Workspace/workspace_wells.h
    src/Core/Domains/Workspace/workspace_gateway.cpp
    src/Core/Domains/Workspace/workspace_gateway.h
    src/Core/Domains/Workspace/workspace_preferences.cpp
    src/Core/Domains/Workspace/workspace_preferences.h
    src/Core/Domains/Workspace/workspace_compose.cpp
    src/Core/Domains/Workspace/workspace_compose.h
    src/Core/Domains/Workspace/workspace_compose_catalog.h
    src/Core/Domains/Shell/shell_navigation.cpp
    src/Core/Domains/Shell/shell_navigation.h
    src/Core/Domains/Shell/recent_items.cpp
    src/Core/Domains/Shell/recent_items.h
    src/Core/Domains/Home/home_modules.cpp
    src/Core/Domains/Home/home_modules.h
    src/Core/Domains/Home/home_items.cpp
    src/Core/Domains/Home/home_items.h
    src/Core/Domains/Documents/document_buffers.cpp
    src/Core/Domains/Documents/document_buffers.h
    src/Core/Support/callback_route.h
    src/Core/Support/core_values.h
    src/Core/Support/js_compat.h
    src/Core/Support/file_identity.cpp
    src/Core/Support/file_identity.h
    src/Core/Support/secret_redaction.cpp
    src/Core/Support/secret_redaction.h
    src/Core/Support/secret_store.cpp
    src/Core/Support/secret_store.h
    src/Core/Support/credential_vault.cpp
    src/Core/Support/credential_vault.h
    src/Core/Support/login_environment.cpp
    src/Core/Support/login_environment.h
    src/Core/Support/app_assets.cpp
    src/Core/Support/app_assets.h
    src/Core/Support/app_profile.cpp
    src/Core/Support/app_profile.h
    src/Core/Support/database_location.cpp
    src/Core/Support/installation_identity.cpp
    src/Core/Support/installation_identity.h
    src/Core/Support/database_location.h
)

file(GLOB ARCHIVIST_CORE_MIGRATIONS
    CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "src/Core/Database/Migrations/*.sql"
    "src/Core/Database/Migrations/*.json"
)

qt_add_resources(archivist-core "archivist-core-migrations"
    PREFIX "/archivist/core/migrations"
    BASE "src/Core/Database/Migrations"
    FILES ${ARCHIVIST_CORE_MIGRATIONS}
)

# What Archivist can do (see src/Core/Domains/Capabilities/README.md).
qt_add_resources(archivist-core "archivist-core-capabilities"
    PREFIX "/archivist/capabilities"
    BASE "src/Core/Domains/Capabilities"
    FILES src/Core/Domains/Capabilities/capabilities.json
)

# The built-in lessons (see src/Core/Domains/Tutorials/README.md).
qt_add_resources(archivist-core "archivist-core-tutorials"
    PREFIX "/archivist/tutorials"
    BASE "src/Core/Domains/Tutorials"
    FILES src/Core/Domains/Tutorials/lessons.json
)

# The built-in Agent Skills (see src/Core/Domains/Skills/SKILLS.md).
file(GLOB ARCHIVIST_BUILT_IN_SKILLS CONFIGURE_DEPENDS
    RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "src/Core/Domains/Skills/builtin/*/*"
)
qt_add_resources(archivist-core "archivist-core-skills"
    PREFIX "/archivist/skills"
    BASE "src/Core/Domains/Skills/builtin"
    FILES ${ARCHIVIST_BUILT_IN_SKILLS}
)

# Archivist's own colors as a VS Code color theme, for export.
qt_add_resources(archivist-core "archivist-core-themes"
    PREFIX "/archivist/themes"
    BASE "src/Core/Domains/Themes"
    FILES src/Core/Domains/Themes/archivist-dark-color-theme.json
)

cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH ARCHIVIST_REPOSITORY_ROOT)

target_include_directories(archivist-core PUBLIC src)

# Provider API keys go to the encrypted credential vault
# (src/Core/Support/CREDENTIAL_VAULT.md): XChaCha20-Poly1305 from the
# vendored Monocypher, built as its own C library so the core's C++
# precompiled header never applies to it.
enable_language(C)
add_library(archivist-monocypher STATIC
    third_party/monocypher/monocypher.c
    third_party/monocypher/monocypher.h
)
target_include_directories(archivist-monocypher PUBLIC third_party/monocypher)
set_target_properties(archivist-monocypher PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
target_link_libraries(archivist-core PRIVATE archivist-monocypher)

# Protected storage for the account sign-in (see
# src/Core/Support/secret_store.h); provider keys never use it.
# macOS uses the Keychain (Security framework, linked below), Windows uses
# Credential Manager (Advapi32). Linux uses the Secret Service through
# libsecret when it is installed (Ubuntu: libsecret-1-dev); without it the
# app still builds, and the sign-in lasts for a session but isn't saved.
if(WIN32)
    target_link_libraries(archivist-core PRIVATE Advapi32)
elseif(UNIX AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSECRET IMPORTED_TARGET libsecret-1)
    endif()
    if(LIBSECRET_FOUND)
        target_link_libraries(archivist-core PRIVATE PkgConfig::LIBSECRET)
        target_compile_definitions(archivist-core PRIVATE ARCHIVIST_HAVE_LIBSECRET)
        message(STATUS "Archivist: saving the account sign-in in the Secret Service (libsecret ${LIBSECRET_VERSION})")
    else()
        message(WARNING "Archivist: libsecret-1 not found, so the account sign-in can't be saved on this build (session-only). API keys are unaffected. Install libsecret-1-dev and reconfigure.")
    endif()
endif()
# Dev builds fall back to the repository's backend/data/archivist.db, its
# frontend/dist/ide and its node_modules/.bin. Release packages turn this off
# so the app only uses its own bundle and Application Support.
option(ARCHIVIST_USE_REPOSITORY_PATHS "Let the app fall back to files in this repository" ON)

if(ARCHIVIST_USE_REPOSITORY_PATHS)
    target_compile_definitions(archivist-core PRIVATE
        ARCHIVIST_REPOSITORY_ROOT="${ARCHIVIST_REPOSITORY_ROOT}"
    )
endif()

# Builds made by Archivist Forge (forge/FORGE.md): the app refuses to start
# without an installation identity beside it unless it was given a
# disposable test profile, so a candidate launched from its build folder or
# copied elsewhere can't open the person's own profile
# (src/Core/Support/installation_identity.h). Off for ordinary builds.
option(ARCHIVIST_INSTALLATION_GUARD "Refuse to start without a Forge installation identity or a test profile" OFF)
if(ARCHIVIST_INSTALLATION_GUARD)
    set_property(SOURCE src/Core/Support/installation_identity.cpp APPEND PROPERTY COMPILE_DEFINITIONS ARCHIVIST_INSTALLATION_GUARD)
endif()

# Developer identities and tools (synthetic users, simulated sign-in; see
# src/Core/Domains/Identity/IDENTITY.md). On in development builds, off in
# release packages, where none of that code is compiled.
option(ARCHIVIST_DEV_TOOLS "Build developer identities and simulated sign-in" ${ARCHIVIST_USE_REPOSITORY_PATHS})
if(ARCHIVIST_DEV_TOOLS)
    target_sources(archivist-core PRIVATE
        src/Core/Domains/Identity/simulated_auth.cpp
        src/Core/Domains/Identity/simulated_auth.h
    )
    target_compile_definitions(archivist-core PUBLIC ARCHIVIST_DEV_TOOLS)
endif()

# Sign-in (Auth0). Public values only: a native app has no client secret, and
# no Management API credentials ever ship. Release builds use the production
# tenant; development builds a separate development tenant, which the
# ARCHIVIST_AUTH0_DOMAIN and ARCHIVIST_AUTH0_CLIENT_ID environment variables
# can override at run time. Empty values build an app that works locally and
# says sign-in isn't set up.
set(ARCHIVIST_AUTH0_DOMAIN "" CACHE STRING "Auth0 tenant domain for release builds")
set(ARCHIVIST_AUTH0_CLIENT_ID "" CACHE STRING "Auth0 native application client ID for release builds")
set(ARCHIVIST_AUTH0_DEV_DOMAIN "" CACHE STRING "Auth0 tenant domain for development builds")
set(ARCHIVIST_AUTH0_DEV_CLIENT_ID "" CACHE STRING "Auth0 native application client ID for development builds")
set_property(SOURCE src/Core/Domains/Identity/auth_config.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    ARCHIVIST_AUTH0_DOMAIN="${ARCHIVIST_AUTH0_DOMAIN}"
    ARCHIVIST_AUTH0_CLIENT_ID="${ARCHIVIST_AUTH0_CLIENT_ID}"
    ARCHIVIST_AUTH0_DEV_DOMAIN="${ARCHIVIST_AUTH0_DEV_DOMAIN}"
    ARCHIVIST_AUTH0_DEV_CLIENT_ID="${ARCHIVIST_AUTH0_DEV_CLIENT_ID}"
)

# CMake 4.1 renamed the SQLite target; older versions only have the old name.
if(TARGET SQLite3::SQLite3)
    set(ARCHIVIST_SQLITE_TARGET SQLite3::SQLite3)
else()
    set(ARCHIVIST_SQLITE_TARGET SQLite::SQLite3)
endif()

target_link_libraries(archivist-core PUBLIC Qt6::Core Qt6::Network ${ARCHIVIST_SQLITE_TARGET})

option(ARCHIVIST_DEBUG_PCH "Precompile stable Qt headers for local Debug C++ builds" ON)

if(ARCHIVIST_DEBUG_PCH AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_precompile_headers(archivist-core PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/Core/Support/stable_pch.h>"
    )
endif()

# The filesystem calls behind AI edit transactions, per platform.
if(WIN32)
    target_sources(archivist-core PRIVATE src/Core/Domains/AI/edit_file_system_windows.cpp)
else()
    target_sources(archivist-core PRIVATE src/Core/Domains/AI/edit_file_system_posix.cpp)
endif()

# The IDE terminal's pseudo-terminal transport, per platform.
if(WIN32)
    target_sources(archivist-core PRIVATE src/Core/Domains/Ide/terminal_process_windows.cpp)
else()
    target_sources(archivist-core PRIVATE src/Core/Domains/Ide/terminal_process_unix.cpp)
endif()

# forkpty() for the IDE terminal lives in libutil outside macOS.
if(UNIX AND NOT APPLE)
    target_link_libraries(archivist-core PUBLIC util)
endif()

# Process memory figures for the Observatory (GetProcessMemoryInfo).
if(WIN32)
    target_link_libraries(archivist-core PUBLIC psapi)
endif()

# SecretStore keeps the account sign-in in the macOS Keychain.
if(APPLE)
    target_link_libraries(archivist-core PUBLIC "-framework Security" "-framework CoreFoundation")
endif()

qt_add_executable(archivist-qt
    src/main.cpp
    src/App/Services/web_engine_bootstrap.cpp
    src/App/Services/web_engine_bootstrap.h
    src/App/Domains/Agent/agent_draft_store.cpp
    src/App/Domains/Agent/agent_draft_store.h
    src/App/Domains/Agent/agent_store.cpp
    src/App/Domains/Agent/agent_store.h
    src/App/Domains/Studio/studio_store.cpp
    src/App/Domains/Studio/studio_store.h
    src/App/Domains/Studio/studio_store_agent.cpp
    src/App/Domains/Studio/studio_store_lab.cpp
    src/App/Domains/Chat/chat_message_model.cpp
    src/App/Domains/Chat/chat_message_model.h
    src/App/Domains/Chat/message_block_parser.cpp
    src/App/Domains/Chat/message_block_parser.h
    src/App/Domains/Chat/chat_text_item.cpp
    src/App/Domains/Chat/chat_text_item.h
    src/App/Domains/Chat/chat_text_layout.cpp
    src/App/Domains/Chat/chat_text_layout.h
    src/App/Domains/Chat/chat_draft_store.cpp
    src/App/Domains/Chat/chat_draft_store.h
    src/App/Domains/Chat/chat_store.cpp
    src/App/Domains/Chat/chat_store.h
    src/App/Domains/Chat/chat_syntax.cpp
    src/App/Domains/Chat/chat_syntax.h
    src/App/Domains/Chat/chat_ui.cpp
    src/App/Domains/Chat/chat_ui.h
    src/App/Domains/Collection/collection_store.cpp
    src/App/Domains/Collection/collection_store.h
    src/App/Domains/Files/markdown_document_bridge.cpp
    src/App/Domains/Files/markdown_document_bridge.h
    src/App/Domains/Files/document_preview_service.cpp
    src/App/Domains/Files/document_preview_service.h
    src/App/Domains/Library/library_store.cpp
    src/App/Domains/Library/library_store.h
    src/App/Domains/Worktree/worktree_store.cpp
    src/App/Domains/Worktree/worktree_store.h
    src/App/Domains/Documents/document_store.cpp
    src/App/Domains/Documents/document_store.h
    src/App/Domains/Documents/unsaved_recovery.cpp
    src/App/Domains/Documents/unsaved_recovery.h
    src/App/Domains/Workspace/keyed_list_model.cpp
    src/App/Domains/Workspace/keyed_list_model.h
    src/App/Domains/Shell/shell_store.cpp
    src/App/Domains/Shell/shell_store.h
    src/App/Domains/Home/home_store.cpp
    src/App/Domains/Home/home_store.h
    src/App/Domains/Onboarding/onboarding_store.cpp
    src/App/Domains/Onboarding/onboarding_store.h
    src/App/Domains/Account/account_store.cpp
    src/App/Domains/Account/account_store.h
    src/App/Domains/Account/hat_store.cpp
    src/App/Domains/Account/hat_store.h
    src/App/Domains/Account/memory_inspector_store.cpp
    src/App/Domains/Account/memory_inspector_store.h
    src/App/Domains/Account/memory_manager_store.cpp
    src/App/Domains/Account/memory_manager_store.h
    src/App/Domains/Toolbox/toolbox_store.cpp
    src/App/Domains/Toolbox/toolbox_store.h
    src/App/Domains/Account/memory_presentation.cpp
    src/App/Domains/Account/memory_presentation.h
    src/App/Domains/Lab/lab_store.cpp
    src/App/Domains/Lab/lab_store.h
    src/App/Domains/Capabilities/capability_store.cpp
    src/App/Domains/Capabilities/capability_store.h
    src/App/Domains/Tutorials/tutorial_store.cpp
    src/App/Domains/Tutorials/tutorial_store.h
    src/App/Domains/Workspace/workspace_store.cpp
    src/App/Domains/Workspace/workspace_store.h
    src/App/Domains/Workspace/workspace_store_agent.cpp
    src/App/Domains/Workspace/workspace_store_templates.cpp
    src/App/Domains/Workspace/workspace_store_composer.cpp
    src/App/Domains/Workspace/workspace_store_magnets.cpp
    src/App/Domains/Workspace/workspace_store_wells.cpp
    src/App/Domains/Workspace/workspace_agent_bridge.cpp
    src/App/Domains/Workspace/workspace_agent_bridge.h
    src/App/Services/runtime_trace_store.cpp
    src/App/Services/runtime_trace_store.h
    src/App/Services/workspace_state_store.cpp
    src/App/Services/workspace_state_store.h
    src/App/Services/qml_services.cpp
    src/App/Services/qml_services.h
    src/App/Services/interface_scale.cpp
    src/App/Services/interface_scale.h
    src/App/Services/library_updates.cpp
    src/App/Services/guarded_application.cpp
    src/App/Services/guarded_application.h
    src/App/Services/library_updates.h
    src/App/Services/live_recorder.cpp
    src/App/Services/live_recorder.h
    src/App/Services/ui_lab.cpp
    src/App/Services/ui_lab.h
    src/App/Services/windows_frame.cpp
    src/App/Services/windows_frame.h
)

set_source_files_properties(
    qml/App/Icons/SetiFont.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(archivist-qt
    URI Archivist
    VERSION 1.0
    QML_FILES
        qml/App.qml
        qml/App/UiLab/UiLabDriver.qml
        qml/App/Theme/Theme.qml
        qml/App/Icons/AppIcon.qml
        qml/App/Icons/LanguageIcon.qml
        qml/App/Icons/SetiFont.qml
        qml/App/Icons/IconButton.qml
        qml/App/Icons/IconRegistry.js
        qml/App/Icons/LanguageRegistry.js
        qml/App/Icons/GeneratedSetiRegistry.js
        qml/App/Files/FileIdentity.js
        qml/App/Workbench/Lab/LabFormat.js
        qml/App/Files/RendererRegistry.js
        qml/App/Files/Renderers/PlainTextRenderer.qml
        qml/App/Files/Renderers/MarkdownRenderer.qml
        qml/App/Files/Renderers/ImageRenderer.qml
        qml/App/Files/Renderers/PdfRenderer.qml
        qml/App/Files/Renderers/DocumentLoadingState.qml
        qml/App/Topbar/Topbar.qml
        qml/App/Topbar/CodeThemePicker.qml
        qml/App/Topbar/ProfileButton.qml
        qml/App/Topbar/ProfileMenu.qml
        qml/App/BackgroundActivity/BackgroundActivityDialog.qml
        qml/App/Dialogs/AppDialog.qml
        qml/App/Dialogs/DialogSection.qml
        qml/App/Settings/SettingsDialog.qml
        qml/App/Tutorials/HelpPopup.qml
        qml/App/Capabilities/CapabilityState.qml
        qml/App/Tutorials/TutorialOverlay.qml
        qml/App/Tutorials/TutorialPlayer.qml
        qml/App/Tutorials/TutorialLink.qml
        qml/App/Tutorials/TutorialTarget.qml
        qml/App/Settings/AIProviders/AIConnectionPanel.qml
        qml/App/Settings/Account/AccountPanel.qml
        qml/App/Settings/Search/EmbeddingSettingsPanel.qml
        qml/App/Settings/Search/SettingsField.qml
        qml/App/Workbench/WorkbenchShell/WorkbenchShell.qml
        qml/App/Workbench/WorkbenchShell/ContentSway.qml
        qml/App/Workbench/WorkbenchShell/EdgeSpring.qml
        qml/App/Workbench/WorkbenchShell/ActivityRail/ActivityRail.qml
        qml/App/Workbench/WorkbenchShell/ActivityRail/RailButton/RailButton.qml
        qml/App/Workbench/WorkbenchShell/SidePanelResizeHandle/SidePanelResizeHandle.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerDock.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerTree/ExplorerTree.js
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceDragSession.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/ExplorerItem/ExplorerItem.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/LibrarySearch/LibrarySearchPanel.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/SemanticIndexStrip/SemanticIndexStrip.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WikiStrip/LibrarianPanel.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WikiStrip/WikiStrip.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar/WorktreeBar.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar/WorktreeRow.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar/WorktreeField.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar/WorktreeActionButton.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorktreeBar/AgentRunningBadge.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/WorkspaceNavigator.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/SidebarBandHeader.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/CollectionEditor.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/CollectionEditorHeader.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/CollectionEditorFooter.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/CollectionMembershipCard.qml
        qml/App/Workbench/WorkbenchShell/ExplorerDock/WorkspaceNavigator/CollectionEditor/ArchivedCollectionsSection.qml
        qml/App/Workbench/WorkbenchShell/StatusBar/StatusBar.qml
        qml/App/Workbench/WorkbenchShell/MotionTuner/MotionTuner.qml
        qml/App/Workbench/Home/HomeView.qml
        qml/App/Workbench/CompactChat/CompactChatComposer.qml
        qml/App/Workbench/Home/HomeComposer.qml
        qml/App/Workbench/Home/HomeSidebar.qml
        qml/App/Workbench/Home/HomeSidebarRow.qml
        qml/App/Workbench/Home/RecentActivityTracker.qml
        qml/App/Workbench/Home/ComposerSourceChip.qml
        qml/App/Workbench/Home/SidebarDialog.qml
        qml/App/Workbench/Home/HomeChip.qml
        qml/App/Workbench/Home/HomeSendButton.qml
        qml/App/Workbench/Home/HomeCard.qml
        qml/App/Workbench/Home/HomePanel.qml
        qml/App/Workbench/Home/HomeListRow.qml
        qml/App/Workbench/Home/HomeKeyedModel.qml
        qml/App/Workbench/Home/HomeModuleFrame.qml
        qml/App/Workbench/Home/HomeModuleGrid.qml
        qml/App/Workbench/Home/HomeCustomizeBar.qml
        qml/App/Workbench/Home/HomeFirstRun.qml
        qml/App/Workbench/Home/Welcome/WelcomeFlow.qml
        qml/App/Workbench/Home/Welcome/WorkspacePreview.qml
        qml/App/Workbench/Home/ResumeModule.qml
        qml/App/Workbench/Home/PinnedModule.qml
        qml/App/Workbench/Home/ActivityModule.qml
        qml/App/Workbench/Home/LayoutsModule.qml
        qml/App/Workbench/Workspace/ChatSurface/ChatSurface.qml
        qml/App/Workbench/Workspace/ChatViewportPolicy.js
        qml/App/Files/FilePreview/FilePreview.qml
        qml/App/Workbench/Workspace/ChatMessage/ChatMessage.qml
        qml/App/Workbench/Workspace/ChatMessage/AIEditProposalCard.qml
        qml/App/Workbench/Workspace/ChatMessage/ChatActionCard.qml
        qml/App/Workbench/Workspace/ChatMessage/TurnSourceChips.qml
        qml/App/Workbench/Workspace/ChatMessage/RunActivityCard.qml
        qml/App/Workbench/Workspace/ChatMessage/RunActivityRow.qml
        qml/App/Workbench/Workspace/ChatMessage/CodeBlock.qml
        qml/App/Workbench/Workspace/ChatMessage/CodeFoldState.js
        qml/App/Workbench/Workspace/ChatMessage/ChatLaunchRegistry.js
        qml/App/Workbench/Workspace/ChatMessage/RunWork.js
        qml/App/Workbench/Workspace/ChatMessage/TimeDivider.qml
        qml/App/Workbench/Workspace/ChatMessage/CometGlyph.qml
        qml/App/Workbench/Workspace/ChatMessage/RichMessageCache.js
        qml/App/Workbench/Workspace/ChatMessage/RichMessageContent.qml
        qml/App/Workbench/Workspace/JumpToLatestButton/JumpToLatestButton.qml
        qml/App/Workbench/ChatDock/ChatDock.qml
        qml/App/Workbench/ChatDock/ChatAgentPicker/ChatAgentPicker.qml
        qml/App/Workbench/ChatDock/ChatComposer/ChatComposer.qml
        qml/App/Workbench/ChatDock/ChatEditor/ChatEditor.qml
        qml/App/Workbench/IdeHost/IdeHost.qml
        qml/App/Workbench/Observatory/ObservatoryView.qml
        qml/App/Graph/SpatialTokens.qml
        qml/App/Graph/GraphGrid.qml
        qml/App/Graph/GraphViewport.qml
        qml/App/Graph/GraphNode.qml
        qml/App/Graph/GraphEdge.qml
        qml/App/Graph/GraphPort.qml
        qml/App/Graph/GraphToolPalette.qml
        qml/App/Workbench/Studio/AgentCard.qml
        qml/App/Workbench/Studio/StudioGraphView.qml
        qml/App/Workbench/Studio/StudioButton.qml
        qml/App/Workbench/Studio/StudioField.qml
        qml/App/Workbench/Studio/StudioToggleRow.qml
        qml/App/Workbench/Studio/StudioSegmented.qml
        qml/App/Workbench/Studio/StudioSelect.qml
        qml/App/Workbench/Studio/StudioInspector.qml
        qml/App/Workbench/Studio/StudioMemberModel.qml
        qml/App/Workbench/Lab/LabView.qml
        qml/App/Workbench/Lab/LabStart.qml
        qml/App/Workbench/Lab/LabDesigner.qml
        qml/App/Workbench/Lab/LabRun.qml
        qml/App/Workbench/Lab/LabTrial.qml
        qml/App/Workbench/Lab/LabTrialColumn.qml
        qml/App/Workbench/Lab/LabCaseGrid.qml
        qml/App/Workbench/Lab/LabMetricChart.qml
        qml/App/Workbench/Lab/LabMeter.qml
        qml/App/Workbench/Lab/LabRailRow.qml
        qml/App/Workbench/Lab/LabEyebrow.qml
        qml/App/Workbench/Lab/LabTag.qml
        qml/App/Agents/AgentEditorSheet.qml
        qml/App/Agents/AgentDefinitionEditor.qml
        qml/App/Agents/AgentDisclosure.qml
        qml/App/Agents/AgentTuningSection.qml
        qml/App/Agents/AgentTraitSlider.qml
        qml/App/Agents/AgentPermissionsSection.qml
        qml/App/Agents/AgentMemorySection.qml
        qml/App/Agents/AgentSkillsSection.qml
        qml/App/Agents/AgentAdvancedSection.qml
        qml/App/Agents/AgentTryPanel.qml
        qml/App/Agents/AgentPortrait.qml
        qml/App/Hats/HatEditor.qml
        qml/App/Hats/HatKnowledge.qml
        qml/App/Hats/HatMemories.qml
        qml/App/Memory/MemoryAttentionCard.qml
        qml/App/Memory/MemoryCard.qml
        qml/App/Memory/MemoryControls.qml
        qml/App/Memory/MemoryFilters.qml
        qml/App/Memory/MemoryView.qml
        qml/App/Toolbox/ToolboxFindingCard.qml
        qml/App/Toolbox/ToolboxRequestCard.qml
        qml/App/Toolbox/ToolboxRow.qml
        qml/App/Toolbox/ToolboxView.qml
        qml/App/Hats/HatButton.qml
        qml/App/Hats/HatPicker.qml
        qml/App/Hats/HatPortrait.qml
        qml/App/Hats/HatTip.qml
        qml/App/Hats/HatTipClock.js
        qml/App/Agents/AgentSectionHeading.qml
        qml/App/Workbench/Studio/StudioYamlView.qml
        qml/App/Workbench/Studio/StudioRunsView.qml
        qml/App/Workbench/Studio/StudioStart.qml
        qml/App/Workbench/Studio/StudioTalk.qml
        qml/App/Workbench/Studio/StudioContextChips.qml
        qml/App/Workbench/Dock/DockWorkspace.qml
        qml/App/Workbench/Dock/DockAnchor.qml
        qml/App/Workbench/Dock/DockTab.qml
        qml/App/Workbench/Dock/DockViewContent.qml
        qml/App/Workbench/Dock/DockEditorHost.qml
        qml/App/Workbench/Dock/DockSplitter.qml
        qml/App/Workbench/Dock/DockSurfaceArea.qml
        qml/App/Workbench/Dock/DockCarry.qml
        qml/App/Workbench/Dock/DockFloatingPanel.qml
        qml/App/Workbench/Dock/DockSidebarSlot.qml
        qml/App/Workbench/Dock/DockDragShield.qml
        qml/App/Workbench/Dock/DockFloatingWindow.qml
        qml/App/Workbench/Dock/DockDropOverlay.qml
        qml/App/Workbench/Dock/DockDialogButton.qml
        qml/App/Workbench/Dock/DockNoticeBar.qml
        qml/App/Workbench/Dock/DockLayoutCard.qml
        qml/App/Workbench/Dock/DockLayoutPicker.qml
        qml/App/Workbench/Dock/DockShelfPicker.qml
        qml/App/Workbench/Dock/DockLayoutThumb.qml
        qml/App/Workbench/Dock/DockMenu.qml
        qml/App/Workbench/Dock/DockMenuItem.qml
        qml/App/Workbench/Dock/DockMenuSeparator.qml
        qml/App/Workbench/Dock/DockPillButton.qml
        qml/App/Workbench/Dock/DockSplitGlyph.qml
        qml/App/Workbench/Dock/DockWell.qml
        qml/App/Workbench/Dock/DockWellIcon.qml
        qml/App/Workbench/Dock/DockWellTip.qml
        qml/App/Workbench/Dock/WellGlow.qml
        qml/App/Workbench/Dock/DockGenie.qml
        qml/App/Workbench/Dock/WellGeometry.js
        qml/App/Workbench/Dock/WellTip.js
        qml/App/Workbench/Dock/TabStrip.js
        qml/App/Workbench/TerminalDock/TerminalDock.qml
        qml/App/Workbench/WorkbenchDock/WorkbenchDock.qml
        qml/App/Workbench/ArtifactDrawer/ArtifactDrawer.qml
        qml/App/Workbench/ArtifactDrawer/ContextInspector/ContextInspector.qml
    RESOURCES
        qml/App/Graph/shaders/grid.frag.qsb
        qml/App/Workbench/Dock/shaders/genie.vert.qsb
        qml/App/Workbench/Dock/shaders/genie.frag.qsb
        qml/App/Workbench/Dock/shaders/genie_shadow.frag.qsb
        qml/App/Files/Renderers/Assets/checkerboard.svg
        qml/App/Icons/THIRD_PARTY_ICONS.md
        ${ARCHIVIST_ICON_ASSETS}
)

# The dark native title bar and border (DwmSetWindowAttribute).
if(WIN32)
    target_link_libraries(archivist-qt PRIVATE dwmapi)
endif()

if(APPLE)
    target_sources(archivist-qt PRIVATE src/App/Services/ui_lab_mac.mm src/App/Services/ui_lab_mac.h)
    target_link_libraries(archivist-qt PRIVATE "-framework AppKit")
endif()

target_link_libraries(archivist-qt
    PRIVATE
        archivist-core
        Qt6::Network
        Qt6::Pdf
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::QuickDialogs2
        Qt6::Svg
        Qt6::WebChannel
        Qt6::WebEngineQuick
)

if(ARCHIVIST_DEBUG_PCH AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_precompile_headers(archivist-qt PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/App/Services/stable_pch.h>"
    )
    message(STATUS "Archivist Debug PCH enabled (core and Qt frontend)")
elseif(CMAKE_BUILD_TYPE STREQUAL "Debug")
    message(STATUS "Archivist Debug PCH disabled")
endif()

set_target_properties(archivist-qt PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME Archivist
    MACOSX_BUNDLE_GUI_IDENTIFIER com.archivist.desktop
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    WIN32_EXECUTABLE TRUE
)

# The Intelligence Lab's runner (src/Core/Domains/Lab/LAB.md): one program
# for people, coding agents and the app, which starts it for every run so
# a run outlives the window and the CLI and the UI run exactly the same
# engine. Built with the app; dev builds find it at its build path.
qt_add_executable(archivist-lab tools/archivist-lab/main.cpp)
target_link_libraries(archivist-lab PRIVATE archivist-core)
set_target_properties(archivist-lab PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)
add_dependencies(archivist-qt archivist-lab)

# Archivist's narrow MCP server (src/Core/Domains/Mcp/MCP.md): one folder,
# read-only, over stdio. Built from its own sources and Qt Core only, so it
# can't reach the database, credentials or the rest of the core.
qt_add_executable(archivist-mcp
    tools/archivist-mcp/main.cpp
    src/Core/Domains/Mcp/mcp_protocol.cpp
    src/Core/Domains/Mcp/mcp_protocol.h
    src/Core/Domains/Mcp/mcp_server.cpp
    src/Core/Domains/Mcp/mcp_server.h
)
target_include_directories(archivist-mcp PRIVATE src)
target_link_libraries(archivist-mcp PRIVATE Qt6::Core)
set_target_properties(archivist-mcp PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)
add_dependencies(archivist-qt archivist-mcp)
target_compile_definitions(archivist-qt PRIVATE ARCHIVIST_LAB_BINARY="$<TARGET_FILE:archivist-lab>")

# Web folders the app serves: the IDE bundle (built by npm run build:ide)
# and the Observatory page. Dev builds read them from this repository. A
# build without repository paths gets a staged copy where AppAssets looks:
# Contents/Resources/ in the macOS bundle, resources/ beside the executable
# elsewhere. `cmake --install` lays them out the same way (Linux: share/archivist).
set(ARCHIVIST_IDE_DIST_DIR "${ARCHIVIST_REPOSITORY_ROOT}/frontend/dist/ide")
set(ARCHIVIST_OBSERVATORY_PAGE_DIR "${ARCHIVIST_REPOSITORY_ROOT}/scripts/observatory/dashboard/public")

if(NOT ARCHIVIST_USE_REPOSITORY_PATHS)
    if(APPLE)
        set(archivist_asset_dir "$<TARGET_BUNDLE_CONTENT_DIR:archivist-qt>/Resources")
    else()
        set(archivist_asset_dir "$<TARGET_FILE_DIR:archivist-qt>/resources")
    endif()
    add_custom_command(TARGET archivist-qt POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${ARCHIVIST_IDE_DIST_DIR}
            -DDESTINATION=${archivist_asset_dir}/ide
            "-DHINT=Run npm run build:ide first."
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageWebAssets.cmake
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${ARCHIVIST_OBSERVATORY_PAGE_DIR}
            -DDESTINATION=${archivist_asset_dir}/observatory
            "-DHINT=The Observatory page lives in scripts/observatory/dashboard/public."
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageWebAssets.cmake
        COMMENT "Staging the IDE bundle and Observatory page beside the app"
        VERBATIM
    )
endif()

include(GNUInstallDirs)
if(APPLE)
    install(TARGETS archivist-qt BUNDLE DESTINATION .)
    set(archivist_install_assets "archivist-qt.app/Contents/Resources")
elseif(WIN32)
    install(TARGETS archivist-qt RUNTIME DESTINATION .)
    set(archivist_install_assets "resources")
else()
    install(TARGETS archivist-qt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    set(archivist_install_assets "${CMAKE_INSTALL_DATADIR}/archivist")
endif()
install(DIRECTORY "${ARCHIVIST_IDE_DIST_DIR}/" DESTINATION "${archivist_install_assets}/ide" OPTIONAL)
install(DIRECTORY "${ARCHIVIST_OBSERVATORY_PAGE_DIR}/" DESTINATION "${archivist_install_assets}/observatory" OPTIONAL)

# A self-contained installation (Forge's packages, forge/FORGE.md#packaging):
# `cmake --install` also copies the Lab runner and MCP server beside the app
# and deploys the Qt runtime the app needs (libraries, QML imports, plugins
# and, on Windows and macOS, WebEngine) with Qt's own deployment script
# (windeployqt or macdeployqt underneath). Linux gets WebEngine's helper,
# resources and locales explicitly (cmake/DeployWebEngineLinux.cmake). Off
# by default, so `cmake --install` of an ordinary build is unchanged.
option(ARCHIVIST_DEPLOY_RUNTIME "Make cmake --install produce a self-contained installation" OFF)
if(ARCHIVIST_DEPLOY_RUNTIME)
    if(APPLE)
        set(archivist_helper_destination "archivist-qt.app/Contents/MacOS")
    elseif(WIN32)
        set(archivist_helper_destination ".")
    else()
        set(archivist_helper_destination "${CMAKE_INSTALL_BINDIR}")
    endif()
    install(TARGETS archivist-lab archivist-mcp RUNTIME DESTINATION "${archivist_helper_destination}")
    if(APPLE)
        # Qt's own QML app script, with Homebrew's linked QML files replaced
        # by real files before macdeployqt reads them, the helpers beside the
        # app given the bundled frameworks, the offscreen platform added for
        # headless checks, and the result signed ad hoc
        # (packaging/macos/DeployBundle.cmake; forge/CMakeLists.txt does the
        # same). The qt6_ function keeps the escaped variables unexpanded.
        set(archivist_qml_root "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_QML}")
        set(archivist_plugins_root "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
        qt6_generate_deploy_script(TARGET archivist-qt OUTPUT_SCRIPT archivist_deploy_script CONTENT "
include(\"${CMAKE_CURRENT_SOURCE_DIR}/../packaging/macos/DeployBundle.cmake\")
qt6_deploy_qml_imports(TARGET archivist-qt PLUGINS_FOUND plugins_found)
archivist_resolve_qml_links(\"\${QT_DEPLOY_PREFIX}/archivist-qt.app\" \"${archivist_qml_root}\")
archivist_add_offscreen_platform(\"\${QT_DEPLOY_PREFIX}/archivist-qt.app\" \"${archivist_plugins_root}\")
qt6_deploy_runtime_dependencies(EXECUTABLE \"archivist-qt.app\"
    ADDITIONAL_EXECUTABLES \"archivist-qt.app/Contents/PlugIns/platforms/libqoffscreen.dylib\" \"archivist-qt.app/Contents/MacOS/archivist-lab\" \"archivist-qt.app/Contents/MacOS/archivist-mcp\"
    ADDITIONAL_MODULES \${plugins_found} NO_TRANSLATIONS)
archivist_sign_bundle(\"\${QT_DEPLOY_PREFIX}/archivist-qt.app\" \"${CMAKE_CURRENT_SOURCE_DIR}/../packaging/macos/Archivist.entitlements\"
    Contents/MacOS/archivist-lab Contents/MacOS/archivist-mcp)
")
    else()
        # What qt_generate_deploy_qml_app_script writes, with the program's
        # path quoted: Qt 6.8 leaves it bare, so packaging from a build
        # folder with a space in it fails (forge/CMakeLists.txt does the same).
        qt6_generate_deploy_script(TARGET archivist-qt OUTPUT_SCRIPT archivist_deploy_script CONTENT "
qt6_deploy_qml_imports(TARGET archivist-qt PLUGINS_FOUND plugins_found)
qt6_deploy_runtime_dependencies(EXECUTABLE \"$<TARGET_FILE:archivist-qt>\"
    ADDITIONAL_MODULES \${plugins_found} GENERATE_QT_CONF NO_TRANSLATIONS)
")
    endif()
    if(WIN32)
        install(CODE "set(QT_DEPLOY_BIN_DIR .)")
        # windeployqt copies Qt only; SQLite's DLL comes from beside the
        # built app (forge/CMakeLists.txt does the same).
        install(CODE "
file(GLOB archivist_sqlite_dlls \"$<TARGET_FILE_DIR:archivist-qt>/sqlite3*.dll\")
if(archivist_sqlite_dlls)
    file(INSTALL \${archivist_sqlite_dlls} DESTINATION \"\${CMAKE_INSTALL_PREFIX}\")
endif()
")
    endif()
    install(SCRIPT "${archivist_deploy_script}")
    if(UNIX AND NOT APPLE)
        install(CODE "set(ARCHIVIST_QT_PREFIX_DIR \"${QT6_INSTALL_PREFIX}\")
set(ARCHIVIST_QT_LIBEXECS \"${QT6_INSTALL_LIBEXECS}\")
set(ARCHIVIST_QT_DATA \"${QT6_INSTALL_DATA}\")
set(ARCHIVIST_QT_TRANSLATIONS \"${QT6_INSTALL_TRANSLATIONS}\")
set(ARCHIVIST_QT_PLUGINS \"${QT6_INSTALL_PLUGINS}\")")
        install(SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/cmake/DeployWebEngineLinux.cmake")
    endif()
endif()

option(ARCHIVIST_BUILD_TESTS "Build native unit tests" OFF)

if(ARCHIVIST_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)

    qt_add_executable(chat-message-model-test
        tests/chat_message_model_test.cpp
        src/App/Domains/Chat/chat_message_model.cpp
        src/App/Domains/Chat/chat_message_model.h
    )
    target_include_directories(chat-message-model-test PRIVATE src)
    target_link_libraries(chat-message-model-test PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(chat-message-model-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME chat-message-model-test COMMAND chat-message-model-test)

    qt_add_executable(message-block-parser-test
        tests/message_block_parser_test.cpp
        src/App/Domains/Chat/message_block_parser.cpp
        src/App/Domains/Chat/message_block_parser.h
    )
    target_include_directories(message-block-parser-test PRIVATE src)
    target_compile_definitions(message-block-parser-test PRIVATE
        ARCHIVIST_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    target_link_libraries(message-block-parser-test PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(message-block-parser-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME message-block-parser-test COMMAND message-block-parser-test)

    qt_add_executable(chat-text-test
        tests/chat_text_test.cpp
        src/App/Domains/Chat/chat_syntax.cpp
        src/App/Domains/Chat/chat_syntax.h
        src/App/Domains/Chat/chat_text_item.cpp
        src/App/Domains/Chat/chat_text_item.h
        src/App/Domains/Chat/chat_text_layout.cpp
        src/App/Domains/Chat/chat_text_layout.h
    )
    target_include_directories(chat-text-test PRIVATE src)
    target_link_libraries(chat-text-test PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick Qt6::Test)
    set_target_properties(chat-text-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME chat-text-test COMMAND chat-text-test)
    set_tests_properties(chat-text-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    qt_add_executable(core-app-profile-test tests/core_app_profile_test.cpp)
    target_link_libraries(core-app-profile-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-app-profile-test PROPERTIES MACOSX_BUNDLE FALSE)
    if(ARCHIVIST_USE_REPOSITORY_PATHS)
        target_compile_definitions(core-app-profile-test PRIVATE ARCHIVIST_TEST_REPOSITORY_ROOT="${ARCHIVIST_REPOSITORY_ROOT}")
    endif()
    add_test(NAME core-app-profile-test COMMAND core-app-profile-test)

    qt_add_executable(core-installation-identity-test tests/core_installation_identity_test.cpp)
    target_link_libraries(core-installation-identity-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-installation-identity-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-installation-identity-test COMMAND core-installation-identity-test)

    qt_add_executable(core-identity-test tests/core_identity_test.cpp)
    target_link_libraries(core-identity-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-identity-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-identity-test COMMAND core-identity-test)

    if(ARCHIVIST_DEV_TOOLS)
        qt_add_executable(account-store-test
            tests/account_store_test.cpp
            src/App/Domains/Account/account_store.cpp
            src/App/Domains/Account/account_store.h
        )
        target_include_directories(account-store-test PRIVATE src)
        target_link_libraries(account-store-test PRIVATE archivist-core Qt6::Test)
        set_target_properties(account-store-test PROPERTIES MACOSX_BUNDLE FALSE)
        add_test(NAME account-store-test COMMAND account-store-test)
    endif()

    qt_add_executable(core-database-location-test tests/core_database_location_test.cpp)
    target_link_libraries(core-database-location-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-database-location-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-database-location-test COMMAND core-database-location-test)

    qt_add_executable(core-secret-settings-test tests/core_secret_settings_test.cpp)
    target_link_libraries(core-secret-settings-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-secret-settings-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-secret-settings-test COMMAND core-secret-settings-test)

    qt_add_executable(core-ai-credential-check-test tests/core_ai_credential_check_test.cpp)
    target_link_libraries(core-ai-credential-check-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-ai-credential-check-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ai-credential-check-test COMMAND core-ai-credential-check-test)

    qt_add_executable(core-credential-vault-test tests/core_credential_vault_test.cpp)
    target_link_libraries(core-credential-vault-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-credential-vault-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-credential-vault-test COMMAND core-credential-vault-test)

    qt_add_executable(core-secret-store-test tests/core_secret_store_test.cpp)
    target_link_libraries(core-secret-store-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-secret-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-secret-store-test COMMAND core-secret-store-test)

    qt_add_executable(core-edit-file-system-test tests/core_edit_file_system_test.cpp)
    target_link_libraries(core-edit-file-system-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-edit-file-system-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-edit-file-system-test COMMAND core-edit-file-system-test)

    qt_add_executable(core-app-assets-test tests/core_app_assets_test.cpp)
    target_link_libraries(core-app-assets-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-app-assets-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-app-assets-test COMMAND core-app-assets-test)

    qt_add_executable(core-observatory-records-test tests/core_observatory_records_test.cpp)
    target_link_libraries(core-observatory-records-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-observatory-records-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-observatory-records-test COMMAND core-observatory-records-test)

    qt_add_executable(core-observatory-live-test tests/core_observatory_live_test.cpp)
    target_link_libraries(core-observatory-live-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-observatory-live-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-observatory-live-test COMMAND core-observatory-live-test)

    # Real (offscreen) windows and frame swaps, drawn by the software renderer.
    qt_add_executable(live-recorder-test
        tests/live_recorder_test.cpp
        src/App/Services/live_recorder.cpp
        src/App/Services/live_recorder.h
    )
    target_include_directories(live-recorder-test PRIVATE src)
    target_link_libraries(live-recorder-test PRIVATE archivist-core Qt6::Gui Qt6::Quick Qt6::Test)
    set_target_properties(live-recorder-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME live-recorder-test COMMAND live-recorder-test)
    set_tests_properties(live-recorder-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

    # The UI Lab's operation collection and stall probe (offscreen).
    qt_add_executable(ui-lab-test
        tests/ui_lab_test.cpp
        src/App/Services/ui_lab.cpp
        src/App/Services/ui_lab.h
        src/App/Services/live_recorder.cpp
        src/App/Services/live_recorder.h
    )
    target_include_directories(ui-lab-test PRIVATE src)
    target_link_libraries(ui-lab-test PRIVATE archivist-core Qt6::Gui Qt6::Quick Qt6::Test)
    set_target_properties(ui-lab-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME ui-lab-test COMMAND ui-lab-test)
    set_tests_properties(ui-lab-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

    # The dark Windows frame: which colours each window's caption takes.
    qt_add_executable(windows-frame-test
        tests/windows_frame_test.cpp
        src/App/Services/windows_frame.cpp
        src/App/Services/windows_frame.h
    )
    target_include_directories(windows-frame-test PRIVATE src)
    target_link_libraries(windows-frame-test PRIVATE Qt6::Gui Qt6::Quick Qt6::Test)
    if(WIN32)
        target_link_libraries(windows-frame-test PRIVATE dwmapi)
    endif()
    set_target_properties(windows-frame-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME windows-frame-test COMMAND windows-frame-test)
    set_tests_properties(windows-frame-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

    qt_add_executable(core-database-test tests/core_database_test.cpp)
    target_link_libraries(core-database-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-database-test PRIVATE
        ARCHIVIST_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    set_target_properties(core-database-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-database-test COMMAND core-database-test)

    qt_add_executable(core-collections-test tests/core_collections_test.cpp)
    target_link_libraries(core-collections-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-collections-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-collections-test COMMAND core-collections-test)

    qt_add_executable(core-agents-test tests/core_agents_test.cpp)
    target_link_libraries(core-agents-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-agents-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-agents-test COMMAND core-agents-test)

    # Agent definitions without a database: commands, extensions, the
    # behaviour compiler, legacy consolidation, starters, portability.
    qt_add_executable(core-agent-behavior-test tests/core_agent_behavior_test.cpp)
    target_link_libraries(core-agent-behavior-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-agent-behavior-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-agent-behavior-test COMMAND core-agent-behavior-test)

    qt_add_executable(core-orchestration-test tests/core_orchestration_test.cpp)
    target_link_libraries(core-orchestration-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-orchestration-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-orchestration-test COMMAND core-orchestration-test)

    qt_add_executable(core-task-runner-test tests/core_task_runner_test.cpp)
    target_link_libraries(core-task-runner-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-task-runner-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-task-runner-test COMMAND core-task-runner-test)

    # Developer tool: validate or run a harness file (agents/README.md).
    qt_add_executable(archivist-harness tools/archivist-harness/main.cpp)
    target_link_libraries(archivist-harness PRIVATE archivist-core)
    set_target_properties(archivist-harness PROPERTIES MACOSX_BUNDLE FALSE WIN32_EXECUTABLE FALSE)

    qt_add_executable(core-agent-harness-test tests/core_agent_harness_test.cpp)
    target_link_libraries(core-agent-harness-test PRIVATE archivist-core Qt6::Test)
    # Reads the shipped personalities and harness in agents/.
    target_compile_definitions(core-agent-harness-test PRIVATE ARCHIVIST_TEST_REPOSITORY_ROOT="${ARCHIVIST_REPOSITORY_ROOT}")
    set_target_properties(core-agent-harness-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-agent-harness-test COMMAND core-agent-harness-test)

    # The Studio draft: YAML, commands, validation, variants (Studio/STUDIO.md).
    qt_add_executable(core-studio-test tests/core_studio_test.cpp)
    target_link_libraries(core-studio-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-studio-test PRIVATE ARCHIVIST_TEST_REPOSITORY_ROOT="${ARCHIVIST_REPOSITORY_ROOT}")
    set_target_properties(core-studio-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-studio-test COMMAND core-studio-test)

    # Studio drafts, versions and the disposable lab that runs them.
    qt_add_executable(core-studio-lab-test tests/core_studio_lab_test.cpp)
    target_link_libraries(core-studio-lab-test PRIVATE archivist-core Qt6::Test Qt6::Network)
    set_target_properties(core-studio-lab-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-studio-lab-test COMMAND core-studio-lab-test)

    # The Agent editor's shared draft over the real core and lab.
    qt_add_executable(agent-draft-store-test
        tests/agent_draft_store_test.cpp
        tests/support/scripted_agents.h
        src/App/Domains/Agent/agent_draft_store.cpp
        src/App/Domains/Agent/agent_draft_store.h
    )
    target_include_directories(agent-draft-store-test PRIVATE src)
    target_link_libraries(agent-draft-store-test PRIVATE archivist-core Qt6::Network Qt6::Qml Qt6::Test)
    set_target_properties(agent-draft-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME agent-draft-store-test COMMAND agent-draft-store-test)
    set_tests_properties(agent-draft-store-test PROPERTIES TIMEOUT 180)

    # Agent profile images: stored in the profile, circular, never exported.
    qt_add_executable(agent-avatar-test
        tests/agent_avatar_test.cpp
        src/App/Domains/Agent/agent_store.cpp
        src/App/Domains/Agent/agent_store.h
    )
    target_include_directories(agent-avatar-test PRIVATE src)
    target_link_libraries(agent-avatar-test PRIVATE archivist-core Qt6::Gui Qt6::Test)
    set_target_properties(agent-avatar-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME agent-avatar-test COMMAND agent-avatar-test)
    set_tests_properties(agent-avatar-test PROPERTIES TIMEOUT 120)

    # The Studio store over the real core and lab with a scripted model:
    # one draft for every surface, stale edits, privacy, spending, runs.
    qt_add_executable(studio-store-test
        tests/studio_store_test.cpp
        tests/support/scripted_agents.h
        src/App/Domains/Studio/studio_store.cpp
        src/App/Domains/Studio/studio_store.h
        src/App/Domains/Studio/studio_store_agent.cpp
        src/App/Domains/Studio/studio_store_lab.cpp
    )
    target_include_directories(studio-store-test PRIVATE src)
    target_link_libraries(studio-store-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(studio-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME studio-store-test COMMAND studio-store-test)
    set_tests_properties(studio-store-test PROPERTIES TIMEOUT 180)

    qt_add_executable(core-agent-security-test tests/core_agent_security_test.cpp)
    target_link_libraries(core-agent-security-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-agent-security-test PRIVATE ARCHIVIST_TEST_REPOSITORY_ROOT="${ARCHIVIST_REPOSITORY_ROOT}")
    set_target_properties(core-agent-security-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-agent-security-test COMMAND core-agent-security-test)

    qt_add_executable(core-harness-connections-test tests/core_harness_connections_test.cpp)
    target_link_libraries(core-harness-connections-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-harness-connections-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-harness-connections-test COMMAND core-harness-connections-test)

    # The acceptance procedure end to end against a scripted OpenAI server:
    # the real tool, the real protocol, no key and no cost.
    find_program(ARCHIVIST_NODE_EXECUTABLE node)
    if(ARCHIVIST_NODE_EXECUTABLE)
        add_test(NAME harness-acceptance-scripted COMMAND ${ARCHIVIST_NODE_EXECUTABLE}
            ${ARCHIVIST_REPOSITORY_ROOT}/scripts/harness-acceptance.mjs --scripted --binary $<TARGET_FILE:archivist-harness>)
        set_tests_properties(harness-acceptance-scripted PROPERTIES TIMEOUT 180)
    endif()

    qt_add_executable(core-task-tools-test tests/core_task_tools_test.cpp)
    target_link_libraries(core-task-tools-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-task-tools-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-task-tools-test COMMAND core-task-tools-test)

    qt_add_executable(core-execution-test tests/core_execution_test.cpp)
    target_link_libraries(core-execution-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-execution-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-execution-test COMMAND core-execution-test)

    qt_add_executable(core-improvement-test tests/core_improvement_test.cpp)
    target_link_libraries(core-improvement-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-improvement-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-improvement-test COMMAND core-improvement-test)

    qt_add_executable(core-mcp-test tests/core_mcp_test.cpp)
    target_link_libraries(core-mcp-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-mcp-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_dependencies(core-mcp-test archivist-mcp)
    target_compile_definitions(core-mcp-test PRIVATE ARCHIVIST_MCP_BINARY="$<TARGET_FILE:archivist-mcp>")
    add_test(NAME core-mcp-test COMMAND core-mcp-test)

    qt_add_executable(core-skills-test tests/core_skills_test.cpp)
    target_link_libraries(core-skills-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-skills-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-skills-test COMMAND core-skills-test)

    qt_add_executable(core-libraries-test tests/core_libraries_test.cpp)
    target_link_libraries(core-libraries-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-libraries-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-libraries-test COMMAND core-libraries-test)

    qt_add_executable(core-library-files-test tests/core_library_files_test.cpp)
    target_link_libraries(core-library-files-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-library-files-test PRIVATE
        ARCHIVIST_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    set_target_properties(core-library-files-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-library-files-test COMMAND core-library-files-test)
    qt_add_executable(core-preparation-test tests/core_preparation_test.cpp)
    target_link_libraries(core-preparation-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-preparation-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-preparation-test COMMAND core-preparation-test)
    qt_add_executable(core-library-path-lookup-test tests/core_library_path_lookup_test.cpp)
    target_link_libraries(core-library-path-lookup-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-library-path-lookup-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-library-path-lookup-test COMMAND core-library-path-lookup-test)
    qt_add_executable(library-store-preview-path-test
        tests/library_store_preview_path_test.cpp
        src/App/Domains/Library/library_store.cpp
        src/App/Domains/Library/library_store.h
    )
    target_include_directories(library-store-preview-path-test PRIVATE src)
    target_link_libraries(library-store-preview-path-test PRIVATE archivist-core Qt6::Gui Qt6::Test)
    set_target_properties(library-store-preview-path-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME library-store-preview-path-test COMMAND library-store-preview-path-test)
    set_tests_properties(library-store-preview-path-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
    qt_add_executable(core-library-file-operations-test tests/core_library_file_operations_test.cpp)
    target_link_libraries(core-library-file-operations-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-library-file-operations-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-library-file-operations-test COMMAND core-library-file-operations-test)
    qt_add_executable(core-chats-test tests/core_chats_test.cpp)
    target_link_libraries(core-chats-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-chats-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-chats-test COMMAND core-chats-test)
    qt_add_executable(core-chat-drafts-test
        tests/core_chat_drafts_test.cpp
        src/App/Domains/Chat/chat_draft_store.cpp
        src/App/Domains/Chat/chat_draft_store.h
    )
    target_include_directories(core-chat-drafts-test PRIVATE src)
    target_link_libraries(core-chat-drafts-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-chat-drafts-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-chat-drafts-test COMMAND core-chat-drafts-test)
    qt_add_executable(core-composer-test tests/core_composer_test.cpp)
    target_link_libraries(core-composer-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-composer-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-composer-test COMMAND core-composer-test)

    qt_add_executable(core-ai-test tests/core_ai_test.cpp)
    target_link_libraries(core-ai-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-ai-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ai-test COMMAND core-ai-test)

    qt_add_executable(core-ai-edit-transactions-test tests/core_ai_edit_transactions_test.cpp)
    target_link_libraries(core-ai-edit-transactions-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-ai-edit-transactions-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ai-edit-transactions-test COMMAND core-ai-edit-transactions-test)

    qt_add_executable(core-context-assembly-test tests/core_context_assembly_test.cpp)
    target_link_libraries(core-context-assembly-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-context-assembly-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-context-assembly-test COMMAND core-context-assembly-test)

    qt_add_executable(core-lab-test tests/core_lab_test.cpp)
    target_link_libraries(core-lab-test PRIVATE archivist-core Qt6::Test Qt6::Network)
    set_target_properties(core-lab-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_dependencies(core-lab-test archivist-lab)
    target_compile_definitions(core-lab-test PRIVATE ARCHIVIST_LAB_BINARY="$<TARGET_FILE:archivist-lab>")
    add_test(NAME core-lab-test COMMAND core-lab-test)
    set_tests_properties(core-lab-test PROPERTIES TIMEOUT 300)

    qt_add_executable(core-retrieval-test tests/core_retrieval_test.cpp)
    target_link_libraries(core-retrieval-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-retrieval-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-retrieval-test COMMAND core-retrieval-test)

    qt_add_executable(core-user-intelligence-test tests/core_user_intelligence_test.cpp)
    target_link_libraries(core-user-intelligence-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-user-intelligence-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-user-intelligence-test COMMAND core-user-intelligence-test)

    qt_add_executable(core-memory-test tests/core_memory_test.cpp)
    target_link_libraries(core-memory-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-memory-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-memory-test COMMAND core-memory-test)

    qt_add_executable(core-knowledge-test tests/core_knowledge_test.cpp)
    target_link_libraries(core-knowledge-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-knowledge-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-knowledge-test COMMAND core-knowledge-test)

    qt_add_executable(core-librarian-test tests/core_librarian_test.cpp)
    target_link_libraries(core-librarian-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-librarian-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-librarian-test COMMAND core-librarian-test)

    qt_add_executable(core-ai-tool-contracts-test tests/core_ai_tool_contracts_test.cpp)
    target_link_libraries(core-ai-tool-contracts-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-ai-tool-contracts-test PRIVATE
        ARCHIVIST_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    set_target_properties(core-ai-tool-contracts-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ai-tool-contracts-test COMMAND core-ai-tool-contracts-test)

    qt_add_executable(core-ai-runtime-test tests/core_ai_runtime_test.cpp)
    target_link_libraries(core-ai-runtime-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-ai-runtime-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ai-runtime-test COMMAND core-ai-runtime-test)

    # Tool latency, tool presentation and per-round overhead (agent-dexterity sprint).
    qt_add_executable(core-tool-bench-test tests/core_tool_bench_test.cpp)
    target_link_libraries(core-tool-bench-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(core-tool-bench-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-tool-bench-test COMMAND core-tool-bench-test)
    # Latency budgets: measured alone, not while every other test starts.
    set_tests_properties(core-tool-bench-test PROPERTIES RUN_SERIAL TRUE)

    # Scans, saves, moves, renames and AI edits each update derived state once (M1 10d).
    qt_add_executable(library-updates-test
        tests/library_updates_test.cpp
        src/App/Services/library_updates.cpp
        src/App/Services/library_updates.h
        src/App/Domains/Library/library_store.cpp
        src/App/Domains/Library/library_store.h
        src/App/Domains/Chat/chat_store.cpp
        src/App/Domains/Chat/chat_store.h
        src/App/Domains/Chat/chat_message_model.cpp
        src/App/Domains/Chat/chat_message_model.h
    )
    target_include_directories(library-updates-test PRIVATE src)
    target_link_libraries(library-updates-test PRIVATE archivist-core Qt6::Gui Qt6::Network Qt6::Test)
    set_target_properties(library-updates-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME library-updates-test COMMAND library-updates-test)
    set_tests_properties(library-updates-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    # An exception escaping an event handler is logged, not fatal.
    qt_add_executable(guarded-application-test
        tests/guarded_application_test.cpp
        src/App/Services/guarded_application.cpp
        src/App/Services/guarded_application.h
    )
    target_include_directories(guarded-application-test PRIVATE src)
    target_link_libraries(guarded-application-test PRIVATE Qt6::Gui Qt6::Test)
    set_target_properties(guarded-application-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME guarded-application-test COMMAND guarded-application-test)
    set_tests_properties(guarded-application-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
    # Editor saves land in their own Library or worktree (M1 9e).
    qt_add_executable(document-saves-test
        tests/document_saves_test.cpp
        src/App/Domains/Documents/document_store.cpp
        src/App/Domains/Documents/document_store.h
        src/App/Domains/Library/library_store.cpp
        src/App/Domains/Library/library_store.h
    )
    target_include_directories(document-saves-test PRIVATE src)
    target_link_libraries(document-saves-test PRIVATE archivist-core Qt6::Gui Qt6::Test)
    set_target_properties(document-saves-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME document-saves-test COMMAND document-saves-test)
    set_tests_properties(document-saves-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

    # ChatStore over the real core and AI runtime with a fake provider (M1 9d).
    qt_add_executable(memory-manager-store-test
        tests/memory_manager_store_test.cpp
        src/App/Domains/Account/memory_manager_store.cpp
        src/App/Domains/Account/memory_manager_store.h
        src/App/Domains/Account/memory_presentation.cpp
        src/App/Domains/Account/memory_presentation.h
    )
    target_include_directories(memory-manager-store-test PRIVATE src)
    target_link_libraries(memory-manager-store-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(memory-manager-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME memory-manager-store-test COMMAND memory-manager-store-test)

    # The Tools and Skills view's store over the real core (Improvement).
    qt_add_executable(toolbox-store-test
        tests/toolbox_store_test.cpp
        src/App/Domains/Toolbox/toolbox_store.cpp
        src/App/Domains/Toolbox/toolbox_store.h
    )
    target_include_directories(toolbox-store-test PRIVATE src)
    target_link_libraries(toolbox-store-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(toolbox-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_dependencies(toolbox-store-test archivist-mcp)
    target_compile_definitions(toolbox-store-test PRIVATE ARCHIVIST_MCP_BINARY="$<TARGET_FILE:archivist-mcp>")
    add_test(NAME toolbox-store-test COMMAND toolbox-store-test)

    qt_add_executable(chat-store-runs-test
        tests/chat_store_runs_test.cpp
        tests/support/fake_openai.h
        src/App/Domains/Chat/chat_store.cpp
        src/App/Domains/Chat/chat_store.h
        src/App/Domains/Chat/chat_message_model.cpp
        src/App/Domains/Chat/chat_message_model.h
    )
    target_include_directories(chat-store-runs-test PRIVATE src)
    target_link_libraries(chat-store-runs-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    set_target_properties(chat-store-runs-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME chat-store-runs-test COMMAND chat-store-runs-test)
    set_tests_properties(chat-store-runs-test PROPERTIES TIMEOUT 120)

    qt_add_executable(core-code-themes-test tests/core_code_themes_test.cpp)
    target_link_libraries(core-code-themes-test PRIVATE archivist-core Qt6::Test)
    target_compile_definitions(core-code-themes-test PRIVATE
        ARCHIVIST_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    set_target_properties(core-code-themes-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-code-themes-test COMMAND core-code-themes-test)

    qt_add_executable(core-worktrees-test tests/core_worktrees_test.cpp)
    target_link_libraries(core-worktrees-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-worktrees-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-worktrees-test COMMAND core-worktrees-test)

    # Copies stdin to stdout: the language server core-ide-test launches.
    add_executable(echo-language-server tests/fixtures/echo_language_server.cpp)
    qt_add_executable(core-ide-test tests/core_ide_test.cpp)
    target_link_libraries(core-ide-test PRIVATE archivist-core Qt6::Network Qt6::Test)
    add_dependencies(core-ide-test echo-language-server)
    target_compile_definitions(core-ide-test PRIVATE ECHO_LANGUAGE_SERVER="$<TARGET_FILE:echo-language-server>")
    set_target_properties(core-ide-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-ide-test COMMAND core-ide-test)

    qt_add_executable(core-shell-test
        tests/core_shell_test.cpp
        src/App/Domains/Shell/shell_store.cpp
        src/App/Domains/Shell/shell_store.h
    )
    target_include_directories(core-shell-test PRIVATE src)
    target_link_libraries(core-shell-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-shell-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-shell-test COMMAND core-shell-test)

    qt_add_executable(core-home-test
        tests/core_home_test.cpp
        src/App/Domains/Home/home_store.cpp
        src/App/Domains/Home/home_store.h
    )
    target_include_directories(core-home-test PRIVATE src)
    target_link_libraries(core-home-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-home-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-home-test COMMAND core-home-test)

    qt_add_executable(core-onboarding-test
        tests/core_onboarding_test.cpp
        src/App/Domains/Onboarding/onboarding_store.cpp
        src/App/Domains/Onboarding/onboarding_store.h
    )
    target_include_directories(core-onboarding-test PRIVATE src)
    target_link_libraries(core-onboarding-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-onboarding-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-onboarding-test COMMAND core-onboarding-test)

    qt_add_executable(core-tutorials-test
        tests/core_tutorials_test.cpp
        src/App/Domains/Tutorials/tutorial_store.cpp
        src/App/Domains/Tutorials/tutorial_store.h
    )
    target_include_directories(core-tutorials-test PRIVATE src)
    target_link_libraries(core-tutorials-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-tutorials-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-tutorials-test COMMAND core-tutorials-test)

    qt_add_executable(core-capabilities-test
        tests/core_capabilities_test.cpp
        src/App/Domains/Capabilities/capability_store.cpp
        src/App/Domains/Capabilities/capability_store.h
    )
    target_include_directories(core-capabilities-test PRIVATE src)
    target_link_libraries(core-capabilities-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-capabilities-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-capabilities-test COMMAND core-capabilities-test)

    qt_add_executable(core-workspace-test tests/core_workspace_test.cpp)
    target_link_libraries(core-workspace-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-workspace-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-workspace-test COMMAND core-workspace-test)

    qt_add_executable(core-magnets-test tests/core_magnets_test.cpp)
    target_link_libraries(core-magnets-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-magnets-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-magnets-test COMMAND core-magnets-test)

    qt_add_executable(core-wells-test tests/core_wells_test.cpp)
    target_link_libraries(core-wells-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-wells-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-wells-test COMMAND core-wells-test)

    qt_add_executable(core-workspace-agent-test tests/core_workspace_agent_test.cpp)
    target_link_libraries(core-workspace-agent-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-workspace-agent-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-workspace-agent-test COMMAND core-workspace-agent-test)

    qt_add_executable(core-document-buffers-test tests/core_document_buffers_test.cpp)
    target_link_libraries(core-document-buffers-test PRIVATE archivist-core Qt6::Test)
    set_target_properties(core-document-buffers-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME core-document-buffers-test COMMAND core-document-buffers-test)

    qt_add_executable(workspace-store-test
        tests/workspace_store_test.cpp
        src/App/Domains/Documents/document_store.cpp
        src/App/Domains/Documents/document_store.h
        src/App/Domains/Documents/unsaved_recovery.cpp
        src/App/Domains/Documents/unsaved_recovery.h
        src/App/Domains/Workspace/keyed_list_model.cpp
        src/App/Domains/Workspace/keyed_list_model.h
        src/App/Domains/Workspace/workspace_store.cpp
        src/App/Domains/Workspace/workspace_store.h
        src/App/Domains/Workspace/workspace_store_agent.cpp
        src/App/Domains/Workspace/workspace_store_templates.cpp
        src/App/Domains/Workspace/workspace_store_composer.cpp
        src/App/Domains/Workspace/workspace_store_magnets.cpp
        src/App/Domains/Workspace/workspace_store_wells.cpp
        src/App/Domains/Workspace/workspace_agent_bridge.cpp
        src/App/Domains/Workspace/workspace_agent_bridge.h
    )
    target_include_directories(workspace-store-test PRIVATE src)
    target_link_libraries(workspace-store-test PRIVATE archivist-core Qt6::Gui Qt6::Test)
    set_target_properties(workspace-store-test PROPERTIES MACOSX_BUNDLE FALSE)
    add_test(NAME workspace-store-test COMMAND workspace-store-test)

    # `archivist-tests` builds every executable registered above (everything
    # but the app), so a test added here is always built before CTest runs
    # it and never shows up as "Not Run". npm run test:native builds it.
    get_property(archivist_directory_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    add_custom_target(archivist-tests)
    foreach(archivist_target IN LISTS archivist_directory_targets)
        get_target_property(archivist_target_type ${archivist_target} TYPE)
        if(archivist_target_type STREQUAL "EXECUTABLE" AND NOT archivist_target STREQUAL "archivist-qt")
            add_dependencies(archivist-tests ${archivist_target})
            # qt_add_executable makes a Windows GUI program by default, and a
            # GUI program's QtTest report never reaches CTest's pipe: a failed
            # test would show no reason. Tests are console programs.
            set_target_properties(${archivist_target} PROPERTIES WIN32_EXECUTABLE FALSE)
            # Every test that can reach the core runs in a disposable
            # profile: never the person's Keychain, settings or AI key.
            # archivist-harness and archivist-lab are tools, not tests: a person runs them with
            # their own connections (harness_connections.h), and CTest gives
            # it a profile and a scripted key.
            get_target_property(archivist_target_links ${archivist_target} LINK_LIBRARIES)
            if("archivist-core" IN_LIST archivist_target_links AND NOT archivist_target STREQUAL "archivist-harness"
               AND NOT archivist_target STREQUAL "archivist-lab")
                target_sources(${archivist_target} PRIVATE tests/support/test_profile_guard.cpp)
            endif()
        endif()
    endforeach()
endif()
