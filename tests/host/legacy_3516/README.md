Unchanged copies of `firmware/central/src/core/` files of firmware 3.5.16 (the firmware a 3.6.0 board rolls
back to). `tests/host/test_rollback_3516.cpp` compiles them in namespace `ysens35` to check that 3.5.16 reads the
blocks 3.6.0 writes (ym-sens/cfg, ch, ch2) and that 3.6.0 takes what 3.5.16 changes (D111 section 13.4).
Do not edit; refresh only if the rollback target changes.
