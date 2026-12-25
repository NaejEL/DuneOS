#pragma once
extern int fake_conflict_warnings;
#define ESP_LOGW(tag, ...) do { (void)(tag); fake_conflict_warnings++; } while (0)
