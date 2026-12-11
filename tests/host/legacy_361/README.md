Unchanged copies of `firmware/central/src/core/` files of firmware 3.6.1, the firmware a 3.6.2
board rolls back to: the event log (`event_log`, `log_format`, `log_types`) and, from the 3.6.2 secrets change on,
`cred_store`. `tests/host/test_rollback_362.cpp` compiles them in namespaces `ylog361` / `ycred361` next to the
current code and checks both ways on one store: what 3.6.2 writes, 3.6.1 reads, and the other way round.

These files are byte for byte the same in 3.5.14, 3.6.0 and 3.6.1, so the tests also cover a rollback to 3.6.0 and
3.5.14. Exception `log_types.h`: 3.6.1 changed one comment against 3.6.0, and 3.5.14 lacks the 3.6.0 source codes
and flags, which the log stores but never interprets.
`kv_store.h` and `seg_store.h` here are shims to the current interfaces (identical in all these versions), not
copies. This was checked against the released sources when the copies were made.

Do not edit the copies; refresh only if the rollback target changes.
