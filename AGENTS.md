# Repository work

- Keep the user's local integration target and the recorded project goal distinct; consult GPT.txt before extending scope.
- Preserve vendor/audio and vendor/optical byte-for-byte against upstream-lock.json. Add adapters in src instead of editing either engine.
- Preserve the optical engine's strict CPU placement and discrete GPU checks.
- Perform local source preparation and nonexecuting static inspection only. Never invoke Lean, Lake or a Lean kernel locally, directly or indirectly.
- Use authorized external GitHub Actions or external native Windows for compiler/runtime verification. Report unavailable verification; do not use local execution as a fallback.
- Distinguish compiled/tested software from measured hardware performance and formal proof status.
- Keep README.md, GPT.txt and INDEX-WORTHY.txt aligned with actual evidence when committing changes.
