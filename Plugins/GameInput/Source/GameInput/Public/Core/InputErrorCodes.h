/**
 * @file InputErrorCodes.h
 * @brief GameInput 模块标准化错误码常量定义
 */

#pragma once

#include "CoreMinimal.h"

namespace Game::InputErrorCodes {
    inline constexpr int32 InvalidArgument = 1;
    inline constexpr int32 SubsystemUnavailable = 2;
    inline constexpr int32 InvalidHandle = 3;
    inline constexpr int32 InputComponentNotFound = 4;
    inline constexpr int32 ActionNotFound = 5;
    inline constexpr int32 BufferFull = 6;
    inline constexpr int32 UnsupportedEngineVersion = 7;
}  // namespace Game::InputErrorCodes
