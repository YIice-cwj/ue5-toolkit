/**
 * @file UGameInputSettings.h
 * @brief GameInput 全局项目配置定义（Project Settings -> Game -> Game Input）
 */

#pragma once

#include "CoreMinimal.h"
#include "Core/GameInputTypes.h"
#include "Engine/DeveloperSettings.h"

#include "UGameInputSettings.generated.h"

/**
 * @brief GameInput 模块项目级全局配置
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Game Input"))
class GAMEINPUT_API UGameInputSettings : public UDeveloperSettings {
    GENERATED_BODY()

public:
    /**
     * @brief 默认构造配置
     */
    UGameInputSettings() = default;

    /**
     * @brief 返回项目设置分类名称
     * @return 分类名称
     */
    FName GetCategoryName() const override;

    /**
     * @brief 输入模式实际下发适配器类型（与 CommonUI 共存时切换为 External）
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Mode")
    EGameInputModeDriver ModeDriver = EGameInputModeDriver::PlayerController;

    /**
     * @brief 分屏场景下是否强制仅允许 Player 0 驱动视口光标可见性
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Mode")
    bool bEnforceSplitScreenPlayerZeroCursorOnly = true;

    /**
     * @brief 修改或重放 IMC 时是否忽略当前按住按键直到松开（防止切界面卡键）
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Context")
    bool bIgnoreAllPressedKeysOnContextChange = true;

    /**
     * @brief 是否启用内置 Slate 物理设备预处理器（使用 CommonUI 设备检测时可关闭）
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Device")
    bool bEnableDevicePreprocessor = true;

    /**
     * @brief 模拟摇杆轴判定有效设备切换的最小死区绝对值
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Device", meta = (ClampMin = "0.0", ClampMax = "1.0"))
    float AnalogDeviceDeadZone = 0.25f;

    /**
     * @brief 鼠标移动判定有效切回键鼠的累计像素位移阈值
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Device", meta = (ClampMin = "0.0"))
    float MouseMoveThresholdPx = 16.0f;

    /**
     * @brief 鼠标移动累计位移的时间衰减窗口（秒，超时无移动则清零累计）
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Device", meta = (ClampMin = "0.0"))
    double MouseAccumulationDecaySeconds = 0.5;

    /**
     * @brief 两次设备切换之间的最小防抖冷却时间（秒）
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Device", meta = (ClampMin = "0.0"))
    double DeviceSwitchCooldownSeconds = 0.15;

    /**
     * @brief 动作级输入缓冲队列默认最大槽位容量
     */
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Buffer", meta = (ClampMin = "1", ClampMax = "64"))
    int32 DefaultBufferCapacity = 16;
};
