/**
 * @file FScopedInputBatch.cpp
 * @brief 合并多次输入上下文与输入模式变更的栈上 RAII 批处理事务守卫实现
 */

#include "System/FScopedInputBatch.h"

#include "System/UGameInputSubsystem.h"

FScopedInputBatch::FScopedInputBatch(UGameInputSubsystem* InSubsystem)
    : SubsystemWeak(InSubsystem) {
    if (InSubsystem != nullptr) {
        InSubsystem->BeginInputBatch();
    }
}

FScopedInputBatch::~FScopedInputBatch() {
    if (UGameInputSubsystem* Subsystem = SubsystemWeak.Get()) {
        Subsystem->EndInputBatch();
    }
}
