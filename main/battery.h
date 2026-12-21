#pragma once
// Returns battery percent 0..100 (or -1 if unknown); mv gets the voltage.
void battery_init(void);
int battery_read(int *mv);
