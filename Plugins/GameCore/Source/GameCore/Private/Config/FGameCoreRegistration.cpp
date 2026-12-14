/**
 * @file FGameCoreRegistration.cpp
 * @brief GameCore 统一注册类实现
 */

#include "Config/FGameCoreRegistration.h"

#include "Engine/GameInstance.h"

#include "Cache/FCachePolicy.h"
#include "Config/FConfigRegistry.h"
#include "Config/GameCompileSwitches.h"
#include "Logging/GameCoreLog.h"

namespace {

/**
 * @brief 注册核心编译期开关到运行时配置表
 * @param Registry 目标配置中心实例
 */
void RegisterCompileSwitches(FConfigRegistry& Registry) {
    Registry.RegisterConfig<bool>(FName(TEXT("Env.IsEditor")), Game::Config::bIsEditor);
    Registry.RegisterConfig<bool>(FName(TEXT("Feature.Test")), Game::Config::bEnableTest);
    Registry.RegisterConfig<bool>(FName(TEXT("Feature.GM")), Game::Config::bEnableGM);
    Registry.RegisterConfig<bool>(FName(TEXT("Dev.DebugDraw")), Game::Config::bEnableDebugDraw);
    Registry.RegisterConfig<bool>(FName(TEXT("Dev.CpuProfiler")), Game::Config::bEnableCpuProfiler);
}

}  // namespace

/**
 * @brief 注册编译开关桥接键（幂等；当传入非空 InGameInstance 时同时向该 PIE 实例对应的世界隔离配置表注册）
 * @param InGameInstance 当前 GameInstance（可空，模块启动阶段传 nullptr 注册全局根表）
 */
void FGameCoreRegistration::RegisterAll(UGameInstance* InGameInstance) {
    RegisterCompileSwitches(FConfigRegistry::Get());
    if (InGameInstance != nullptr) {
        RegisterCompileSwitches(FConfigRegistry::Get(InGameInstance));
    }
    GAMECORE_LOG(
        LogGameCoreConfig,
        Verbose,
        TEXT("【核心注册】已完成编译期开关桥接键注册（含实例：%s）。"),
        InGameInstance != nullptr ? TEXT("是") : TEXT("否")
    );
}

/**
 * @brief 注销注册项（统一接口签名；配置项为进程级/会话级幂等资源，无需破坏性注销）
 * @param UnusedGameInstance 当前 GameInstance（保留接口签名）
 */
void FGameCoreRegistration::UnregisterAll(UGameInstance* UnusedGameInstance) {
    (void)UnusedGameInstance;
    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【核心注册】收到 UnregisterAll 会话注销通知（全局配置项保持幂等常驻）。"));
}

/**
 * @brief 注册某业务域的缓存策略默认键（Cache.{Domain}.*，幂等；Domain 为 None 时记录告警并忽略）
 * @param Domain 业务域名称（由游戏层提供，框架层不感知具体域名）
 */
void FGameCoreRegistration::RegisterCacheDomain(const FName& Domain) {
    FCachePolicy::RegisterDomainDefaults(Domain);
}
