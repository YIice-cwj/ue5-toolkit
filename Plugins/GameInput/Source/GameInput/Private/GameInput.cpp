/**
 * @file GameInput.cpp
 * @brief GameInput 运行时模块生命周期与专属日志分类注册实现
 */

#include "GameInput.h"

#include "GameInputLog.h"

GAME_REGISTER_MODULE_LOG(LogGameInput);

void FGameInputModule::StartupModule() {
    GAME_LOG(Log, TEXT("【GameInput】输入编排与策略工具模块初始化完成。"));
}

void FGameInputModule::ShutdownModule() {
    GAME_LOG(Log, TEXT("【GameInput】输入编排与策略工具模块卸载完成。"));
}

IMPLEMENT_MODULE(FGameInputModule, GameInput)
