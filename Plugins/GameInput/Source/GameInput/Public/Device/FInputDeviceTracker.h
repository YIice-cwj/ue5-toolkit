/**
 * @file FInputDeviceTracker.h
 * @brief 纯 C++ 多设备自动感知与死区/位移/冷却防抖状态机声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"

/**
 * @brief 进入设备识别状态机的原始物理事件大类
 */
enum class EGameInputRawEventType : uint8 {
    KeyDown,
    AnalogAxis,
    MouseMove,
    MouseButton,
    Touch
};

/**
 * @brief 设备防抖状态机运行参数配置
 */
struct GAMEINPUT_API FInputDeviceTrackerConfig {
    /**
     * @brief 模拟摇杆轴触发有效设备切换的最小绝对值死区
     */
    float AnalogDeadZone = 0.25f;

    /**
     * @brief 鼠标移动触发切回键鼠的累计像素位移阈值
     */
    float MouseMoveThresholdPx = 16.0f;

    /**
     * @brief 鼠标移动累计位移的时间衰减窗口（秒，超过该间隔后重新累计）
     */
    double MouseAccumulationDecaySeconds = 0.5;

    /**
     * @brief 两次设备切换之间的最小防抖冷却时间（秒）
     */
    double SwitchCooldownSeconds = 0.15;
};

/**
 * @brief 向设备跟踪状态机投递的纯数据物理事件
 */
struct GAMEINPUT_API FGameInputDeviceEvent {
    /**
     * @brief 物理事件大类
     */
    EGameInputRawEventType EventType = EGameInputRawEventType::KeyDown;

    /**
     * @brief 识别来源设备类型
     */
    EGameInputDeviceType SourceDevice = EGameInputDeviceType::Unknown;

    /**
     * @brief 识别出的手柄外观家族
     */
    EGameGamepadFamily SourceGamepadFamily = EGameGamepadFamily::None;

    /**
     * @brief 模拟轴输入绝对值或参考幅度
     */
    float AnalogAbsValue = 0.0f;

    /**
     * @brief 鼠标指针移动增量（像素）
     */
    FVector2D MouseDelta = FVector2D::ZeroVector;

    /**
     * @brief 事件发生时的单调时间戳（秒）
     */
    double TimestampSeconds = 0.0;

    /**
     * @brief 诊断切换原因标签
     */
    FName ReasonName = NAME_None;
};

/**
 * @brief 纯 C++ 物理设备感知与防抖状态机（零 Slate 与 UWorld 依赖）
 */
class GAMEINPUT_API FInputDeviceTracker {
public:
    /**
     * @brief 构造设备跟踪状态机
     * @param InConfig 防抖参数配置
     */
    explicit FInputDeviceTracker(const FInputDeviceTrackerConfig& InConfig = FInputDeviceTrackerConfig());

    /**
     * @brief 更新防抖参数配置
     * @param InConfig 新防抖参数配置
     */
    void SetConfig(const FInputDeviceTrackerConfig& InConfig);

    /**
     * @brief 获取当前防抖参数配置
     * @return 配置常量引用
     */
    [[nodiscard]] const FInputDeviceTrackerConfig& GetConfig() const noexcept {
        return Config;
    }

    /**
     * @brief 消费一条物理输入事件并评估是否发生有效设备切换
     * @param Event 纯数据输入事件
     * @return 设备大类或手柄家族发生变化返回 true
     */
    bool ProcessEvent(const FGameInputDeviceEvent& Event);

    /**
     * @brief 从外部输入源直接注入设备状态（如 CommonUI 接管模式）
     * @param DeviceType 目标设备大类
     * @param GamepadFamily 目标手柄家族
     * @param TimestampSeconds 变更时间戳
     * @param ReasonName 诊断原因名
     * @return 状态发生实际变更返回 true
     */
    bool ForceSetDevice(
        EGameInputDeviceType DeviceType,
        EGameGamepadFamily GamepadFamily = EGameGamepadFamily::None,
        double TimestampSeconds = 0.0,
        FName ReasonName = NAME_None
    );

    /**
     * @brief 获取当前活跃输入设备大类
     * @return 活跃设备大类
     */
    [[nodiscard]] EGameInputDeviceType GetActiveDeviceType() const noexcept {
        return ActiveDeviceType;
    }

    /**
     * @brief 获取当前活跃手柄外观家族
     * @return 手柄家族枚举
     */
    [[nodiscard]] EGameGamepadFamily GetActiveGamepadFamily() const noexcept {
        return ActiveGamepadFamily;
    }

    /**
     * @brief 获取最近一次设备切换的诊断原因名
     * @return 原因标识名称
     */
    [[nodiscard]] FName GetLastSwitchReason() const noexcept {
        return LastSwitchReason;
    }

    /**
     * @brief 获取最近一次发生设备切换的时间戳（秒）
     * @return 单调时间戳
     */
    [[nodiscard]] double GetLastSwitchTimeSeconds() const noexcept {
        return LastSwitchTimeSeconds;
    }

    /**
     * @brief 重置设备状态机至初始未知状态
     */
    void Reset();

private:
    bool EvaluateMouseMove(const FGameInputDeviceEvent& Event);

private:
    FInputDeviceTrackerConfig Config;
    EGameInputDeviceType ActiveDeviceType = EGameInputDeviceType::Unknown;
    EGameGamepadFamily ActiveGamepadFamily = EGameGamepadFamily::None;
    FName LastSwitchReason = NAME_None;
    double LastSwitchTimeSeconds = -1000.0;
    double LastMouseMoveTimeSeconds = -1000.0;
    float AccumulatedMouseMovePx = 0.0f;
    bool bHasEverSwitched = false;
};
