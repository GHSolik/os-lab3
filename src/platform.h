#ifndef PLATFORM_H
#define PLATFORM_H

#include <cstdint>
#include <cstddef>
#include <string>

void format_time(char* buf, std::size_t size);
int64_t mono_ms();
void sleep_ms(int64_t ms);
long my_pid();
std::string self_path();

#endif
