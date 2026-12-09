/**
 * @file UGameInputDeviceSubsystem.h
 * @brief GameInstance 级单例物理设备采集与分屏/多 PIE 路由子系统声明
 */

#pragma once

#include "CoreMinimal.h"
#include "Device/FInputDeviceTracker.h"
#include "Subsystems/GameInstanceSubsystem.h"

#include "UGameInputDeviceSubsystem.generated.h"

class FGameInputPreprocessor;
class FSlateApplication;
class UGameInputSubsystem;

/**
 * @brief GameInstance 级输入设备感知路由子系统（持有唯一 Slate IInputProcessor，按 UserIndex 与 PIE 视口隔离）
 */
UCLASS()
class GAMEINPUT_API UGameInputDeviceSubsystem : public UGameInstanceSubsystem {
    GENERATED_BODY()

public:
    /**
     * @brief 默认构造函数
     */
    UGameInputDeviceSubsystem() = default;

    /**
     * @brief 虚析构函数
     */
    ~UGameInputDeviceSubsystem() override = default;

    /**
     * @brief 从上下文对象解析所属 UGameInputDeviceSubsystem
     * @param WorldContextObject 世界上下文对象
     * @return 子系统指针，上下文无效或为 Dedicated Server 时返回 nullptr
     */
    [[nodiscard]] static UGameInputDeviceSubsystem* Get(const UObject* WorldContextObject);

    /**
     * @brief 控制子系统实例化条件（Dedicated Server 下不创建）
     * @param Outer 宿主 GameInstance
     * @return 非 Dedicated Server 返回 true
     */
    bool ShouldCreateSubsystem(UObject* Outer) const override;

    /**
     * @brief 初始化子系统并按配置注册唯一 Slate 预处理器
     * @param Collection 子系统依赖收集器
     */
    void Initialize(FSubsystemCollectionBase& Collection) override;

    /**
     * @brief 反初始化并强制注销 Slate 预处理器
     */
    void Deinitialize() override;

    /**
     * @brief 运行期启停内置 Slate 物理设备预处理器（支持 CommonUI 接管时热关闭）
     * @param bEnabled true 启用，false 停用并注销
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Device")
    void SetDevicePreprocessorEnabled(bool bEnabled);

    /**
     * @brief 查询内置 Slate 预处理器当前是否处于已注册激活态
     * @return 已注册激活返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    bool IsDevicePreprocessorRegistered() const noexcept {
        return Preprocessor.IsValid();
    }

    /**
     * @brief 校验 Slate 事件是否属于本 GameInstance 对应的窗口与用户（防止多 PIE 串输入）
     * @param SlateApp Slate 应用引用
     * @param SlateUserIndex 事件携带的 Slate 用户索引
     * @return 属于本实例视口焦点返回 true
     */
    [[nodiscard]] bool ShouldAcceptSlateEvent(const FSlateApplication& SlateApp, int32 SlateUserIndex) const;

    /**
     * @brief 按 Slate UserIndex 查找匹配的 LocalPlayer 并投递设备事件
     * @param SlateUserIndex Slate 用户索引
     * @param Event 纯数据设备事件
     * @return 成功投递并触发设备变更返回 true
     */
    bool RouteDeviceEventBySlateUserIndex(int32 SlateUserIndex, const FGameInputDeviceEvent& Event);

    /**
     * @brief 按 LocalPlayer 数组索引投递设备事件（供无头测试模拟分屏双人路由）
     * @param LocalPlayerIndex 本地玩家下标（0 起始）
     * @param Event 纯数据设备事件
     * @return 成功投递并触发设备变更返回 true
     */
    bool RouteDeviceEventToPlayerIndex(int32 LocalPlayerIndex, const FGameInputDeviceEvent& Event);

private:
    void RegisterPreprocessorIfAllowed();
    void UnregisterPreprocessor();
    UGameInputSubsystem* FindInputSubsystemForSlateUserIndex(int32 SlateUserIndex) const;

private:
    TSharedPtr<FGameInputPreprocessor> Preprocessor;
    bool bPreprocessorEnabled = true;
};
