#pragma once

void norns_hello_start(void);
void norns_hello_ok(void);
// morns: 1 while the boot animation runs, until it has posted its ready
// event (#165).
int norns_hello_active(void);

int norns_hello(int);
