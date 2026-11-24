# Local build cleanup

- Use a task-specific directory under `build/` for disposable local build outputs and temporary dependencies.
- After verification, remove the temporary build directories, downloaded installers, extracted dependencies, and intermediate files created for the task. Clean up after failed builds too.
- Preserve pre-existing files and any outputs the user asks to keep. If cleanup is blocked, report the path and the reason.
