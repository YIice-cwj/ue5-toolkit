/**
 * @file GameCoreLog.h
 * @brief GameCore 底座模块统一日志分类声明与编译期受控日志宏
 */

#pragma once

#include "CoreMinimal.h"
#include "Logging/LogMacros.h"

#include "Config/GameCompileSwitches.h"

GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCore, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreAsync, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreConfig, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreCache, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreListener, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreState, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreDeterminism, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreRandom, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreContainers, Log, All);
GAMECORE_API DECLARE_LOG_CATEGORY_EXTERN(LogGameCoreMemory, Log, All);

/**
 * @brief 编译期受控的 GameCore 统一日志输出宏（受 Game::Config::bEnableLog 零开销裁剪）
 * @param CategoryName 日志分类名（如 LogGameCoreAsync）
 * @param Verbosity 日志详细级别（如 Log, Warning, Error, Verbose）
 * @param Format 格式化文本字符串
 */
#define GAMECORE_LOG(CategoryName, Verbosity, Format, ...) \
    do { \
        if constexpr (::Game::Config::bEnableLog) { \
            UE_LOG(CategoryName, Verbosity, Format, ##__VA_ARGS__); \
        } \
    } while (false)
