#pragma once
extern int fake_klog_errors;
#define klog_e(tag, ...) do { (void)(tag); fake_klog_errors++; } while (0)
