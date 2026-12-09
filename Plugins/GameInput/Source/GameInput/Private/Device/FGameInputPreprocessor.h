/**
 * @file FGameInputPreprocessor.h
 * @brief Slate IInputProcessor 物理设备采集预处理器私有声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Device/FInputDeviceTracker.h"
#include "Framework/Application/IInputProcessor.h"
#include "InputCoreTypes.h"
#include "UObject/WeakObjectPtrTemplates.h"

class UGameInputDeviceSubsystem;

/**
 * @brief 拦截 Slate 原始物理输入并按 UserIndex 与 PIE 视口归属转发给 UGameInputDeviceSubsystem 的私有预处理器
 */
class FGameInputPreprocessor final : public IInputProcessor {
public:
    /**
     * @brief 构造预处理器
     * @param InOwnerSubsystem 所属设备子系统指针
     */
    explicit FGameInputPreprocessor(UGameInputDeviceSubsystem* InOwnerSubsystem);

    /**
     * @brief 每帧回调（本预处理器无轮询逻辑）
     * @param DeltaTime 帧耗时
     * @param SlateApp Slate 应用实例
     * @param Cursor 游标引用
     */
    void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override;

    /**
     * @brief 物理按键按下回调
     * @param SlateApp Slate 应用实例
     * @param InKeyEvent 按键事件
     * @return 始终返回 false 不拦截输入流
     */
    bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override;

    /**
     * @brief 模拟摇杆轴事件回调
     * @param SlateApp Slate 应用实例
     * @param InAnalogInputEvent 模拟输入事件
     * @return 始终返回 false 不拦截输入流
     */
    bool HandleAnalogInputEvent(FSlateApplication& SlateApp, const FAnalogInputEvent& InAnalogInputEvent) override;

    /**
     * @brief 鼠标移动事件回调
     * @param SlateApp Slate 应用实例
     * @param MouseEvent 指针事件
     * @return 始终返回 false 不拦截输入流
     */
    bool HandleMouseMoveEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;

    /**
     * @brief 鼠标按下与触控事件回调
     * @param SlateApp Slate 应用实例
     * @param MouseEvent 指针事件
     * @return 始终返回 false 不拦截输入流
     */
    bool HandleMouseButtonDownEvent(FSlateApplication& SlateApp, const FPointerEvent& MouseEvent) override;

    /**
     * @brief 鼠标滚轮事件回调
     * @param SlateApp Slate 应用实例
     * @param InWheelEvent 滚轮事件
     * @param InGestureEvent 手势事件指针
     * @return 始终返回 false 不拦截输入流
     */
    bool HandleMouseWheelOrGestureEvent(
        FSlateApplication& SlateApp,
        const FPointerEvent& InWheelEvent,
        const FPointerEvent* InGestureEvent
    ) override;

    /**
     * @brief 获取诊断调试名称
     * @return 调试名称字符串
     */
    const TCHAR* GetDebugName() const override {
        return TEXT("GameInputDevicePreprocessor");
    }

    /**
     * @brief 将按键按下事件分类为纯数据设备事件
     * @param Key 物理键
     * @param TimestampSeconds 时间戳
     * @param OutEvent 输出设备事件
     * @return 按键有效且可识别返回 true
     */
    static bool ClassifyKeyDown(const FKey& Key, double TimestampSeconds, FGameInputDeviceEvent& OutEvent);

    /**
     * @brief 将模拟摇杆输入事件分类为纯数据设备事件
     * @param Key 模拟轴键
     * @param AnalogValue 轴数值
     * @param TimestampSeconds 时间戳
     * @param OutEvent 输出设备事件
     * @return 属于有效手柄模拟轴返回 true
     */
    static bool ClassifyAnalog(
        const FKey& Key,
        float AnalogValue,
        double TimestampSeconds,
        FGameInputDeviceEvent& OutEvent
    );

    /**
     * @brief 将指针移动事件分类为键鼠或触控设备事件
     * @param Delta 指针位移增量
     * @param bIsTouch 是否触控事件
     * @param TimestampSeconds 时间戳
     * @return 分类后的设备事件
     */
    static FGameInputDeviceEvent ClassifyPointerMove(
        const FVector2D& Delta,
        bool bIsTouch,
        double TimestampSeconds
    );

    /**
     * @brief 将指针按下事件分类为键鼠或触控设备事件
     * @param EffectingButton 触发按键
     * @param bIsTouch 是否触控事件
     * @param TimestampSeconds 时间戳
     * @return 分类后的设备事件
     */
    static FGameInputDeviceEvent ClassifyPointerDown(
        const FKey& EffectingButton,
        bool bIsTouch,
        double TimestampSeconds
    );

    /**
     * @brief 构造鼠标滚轮设备事件
     * @param TimestampSeconds 时间戳
     * @return 分类后的设备事件
     */
    static FGameInputDeviceEvent ClassifyMouseWheel(double TimestampSeconds);

    /**
     * @brief 从名称标识特征推导手柄外观家族（未命中明确厂商时返回 None）
     * @param IdentifierName 按键名或硬件设备标识名
     * @return 识别出的手柄家族枚举
     */
    static EGameGamepadFamily ResolveGamepadFamilyFromName(FName IdentifierName);

    /**
     * @brief 从按键名称特征推导手柄外观家族
     * @param Key 手柄按键
     * @return 识别出的手柄家族枚举
     */
    static EGameGamepadFamily ResolveGamepadFamily(const FKey& Key);

private:
    void DispatchSlateEvent(const FSlateApplication& SlateApp, int32 UserIndex, const FGameInputDeviceEvent& Event) const;

private:
    TWeakObjectPtr<UGameInputDeviceSubsystem> OwnerSubsystemWeak;
};
