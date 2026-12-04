# Multi-Agent Workflow Reference (Claude Code & Antigravity)

This reference complements [AGENTS.md](../AGENTS.md) with tool-specific configuration details for **Claude Code** (primary) and **Google Antigravity**.

## Shared Role Instructions

Each role's instructions live once in `.agents/roles/<role>.md` and are shared by both tools. Tool-specific agent files only set model/tools and point to `.agents/roles/`. **Edit role behaviour in `.agents/roles/`, never in the tool-specific wrapper files.**

| Role | Shared instructions | Claude Code wrapper (model / tools) | Antigravity wrapper (model / tools) |
| :--- | :--- | :--- | :--- |
| Hardware & Protocol Analyst | `.agents/roles/hardware_analyst.md` | `.claude/agents/hardware_analyst.md` (`opus`, high; Read, Grep, Glob, WebFetch, WebSearch) | `.agents/agents/hardware_analyst.md` (`pro`; `view_file`, `grep_search`) |
| Embedded Coder | `.agents/roles/embedded_coder.md` | `.claude/agents/embedded_coder.md` (`sonnet`; Read, Write, Edit, Grep, Glob, `mcp__ollama-local-coder__gemma4_code`) | `.agents/agents/embedded_coder.md` (`flash`; `view_file`, `grep_search`, `replace_file_content`) |
| QA & Test Runner | `.agents/roles/qa_tester.md` | `.claude/agents/qa_tester.md` (`haiku`; Bash, Read, Grep, Glob) | `.agents/agents/qa_tester.md` (`flash`; `view_file`, `grep_search`, `run_command`) |
| Security & Code Reviewer | `.agents/roles/code_reviewer.md` | `.claude/agents/code_reviewer.md` (`opus`, high; Read, Grep, Glob, `mcp__ollama-local-coder__gemma4_review`) | `.agents/agents/code_reviewer.md` (`pro`; `view_file`, `grep_search`) |

## Workflow Diagram

```mermaid
flowchart TD
    User(["User Request"]) --> Step1["1. Orchestrator: Plan & Risk Tier"]
    Step1 --> Fast{"Small low-risk edit (<30 lines)?"}
    Fast -- Yes --> FastDo["Orchestrator: Direct Edit + Targeted Check"]
    FastDo --> Step6["5. Reviewer (pro/opus) or local gemma4_review"]
    Fast -- No --> Step2{"Needs hardware/protocol spec?"}
    Step2 -- Yes --> Step3["2. hardware_analyst (strong): Spec"]
    Step2 -- No --> Step4["3. embedded_coder: Implement"]
    Step3 --> Step4
    Step4 --> Step5["4. qa_tester: Targeted Build & Tests"]
    Step5 -- Fail --> Step4
    Step5 -- Pass --> Step6
    Step6 -- Changes needed --> Step4
    Step6 -- Approved --> Step7["6. Orchestrator: PR + Green CI + Delivery"]
    Step5 -- Round 3 fail --> Stop["Round 3 reached: User decides"]
    Step6 -- Round 3 changes --> Stop
```

## Tool-Specific Notes

### Claude Code
- `.claude/agents/` is loaded at session start; start a new session after editing those files.
- `.mcp.json` registers the local `ollama-local-coder` MCP server (`gemma4:12b` via Ollama: `gemma4_code`, `gemma4_review`, `gemma4_summarize`). `.claude/settings.json` sets `MCP_TOOL_TIMEOUT=180000` (180 s) so local model cold-starts and large responses do not hit the 60 s default.
- `qa_tester`'s command limits are enforced by `.claude/settings.json` running `.claude/hooks/qa_bash_guard.py` before every Bash call. When the caller is `qa_tester`, it blocks non-read-only git commands, `pio` upload targets, `build_and_flash*.py` without `--compile-only`, OTA, esptool, bench flashers, and nested shells. Other agents and the main session are unaffected. Tests: `tests/test_qa_bash_guard.py`.
- `hardware_analyst` defaults to `effort: high`. For specs that touch RF framing, crypto/KDF/replay, or register-level timing, invoke it with `effort="max"`.
- For low-risk reviews, the Orchestrator saves the diff under `scratch/` and calls `mcp__ollama-local-coder__gemma4_review` directly without spawning `code_reviewer`. If `code_reviewer` is invoked for a low-risk change, pass `model="sonnet"` and `effort="medium"` (or `model="haiku"`, `effort="low"` for trivial checks) because the wrapper defaults (`opus`, `effort: high`) apply unless overridden. Sensitive reviews keep `opus` and never use `gemma4_review`; pass `effort="max"` only for RF framing, crypto/KDF/replay, ISR/DMA or flash/counter-log changes.

### Google Antigravity
- `AGENTS.md` is loaded as an always-on rule; `.agents/agents/` defines custom subagents (`model` accepts only `pro`, `flash`, or `inherit`).
- Read-only roles get no `run_command` and no write tool. Because there is no pre-command hook for `qa_tester`, its role file states the forbidden commands strictly and the Orchestrator verifies them.
- Documented tool names in `.agents/agents/`: `view_file`, `grep_search`, `replace_file_content`, `run_command` (unknown frontmatter keys like `mcpServers` or misspelled tool names can prevent a subagent from loading or make it hang).
- Local `ollama-local-coder` MCP (`gemma4_code`, `gemma4_review`, `gemma4_summarize`) is configured with a 180 s timeout in `.antigravity/mcp.json` / `.agents/mcp_config.json` and is called directly by the Orchestrator for low-risk reviews (`gemma4_review`) and log summaries (`gemma4_summarize`).
- For cross-family second opinions, the Orchestrator may run `code_reviewer` in a Claude Code session on the same diff under `scratch/`.
