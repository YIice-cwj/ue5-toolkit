/**
 * @file UGameInputSubsystem.h
 * @brief LocalPlayer 级输入编排门面子系统（IMC 分层栈、可插拔输入模式仲裁、设备状态与调试快照）
 */

#pragma once

#include "CoreMinimal.h"
#include "Context/FInputContextStack.h"
#include "Core/GameInputTypes.h"
#include "Core/TGameInputLeaseToken.h"
#include "Device/FInputDeviceTracker.h"
#include "Engine/TimerHandle.h"
#include "InputCoreTypes.h"
#include "Mode/FInputModeArbiter.h"
#include "Subsystems/LocalPlayerSubsystem.h"
#include "Templates/SharedPointer.h"
#include "Types/TGameResult.h"

#include "UGameInputSubsystem.generated.h"

class APlayerController;
class FEnhancedInputModeAdapter;
class FInputContextEngineSync;
class FInputOwnerLeaseRegistry;
class FPlayerControllerModeAdapter;
class UEnhancedInputLocalPlayerSubsystem;
class UGameInputConfig;
class UInputAction;
class UInputMappingContext;
class ULocalPlayer;

/**
 * @brief 每个本地玩家独享的输入编排子系统（跨地图存活，Dedicated Server 自动不实例化）
 */
UCLASS()
class GAMEINPUT_API UGameInputSubsystem : public ULocalPlayerSubsystem {
    GENERATED_BODY()

public:
    /**
     * @brief 默认构造函数
     */
    UGameInputSubsystem();

    /**
     * @brief 虚析构函数
     */
    ~UGameInputSubsystem() override;

    /**
     * @brief 从 LocalPlayer 获取对应 UGameInputSubsystem
     * @param LocalPlayer 本地玩家对象指针
     * @return 子系统指针，入参无效时返回 nullptr
     */
    [[nodiscard]] static UGameInputSubsystem* Get(const ULocalPlayer* LocalPlayer);

    /**
     * @brief 从 PlayerController 所属的 LocalPlayer 获取对应 UGameInputSubsystem
     * @param PlayerController 本地玩家控制器指针
     * @return 子系统指针，非本地玩家或未就绪时返回 nullptr
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|System")
    static UGameInputSubsystem* GetFromController(const APlayerController* PlayerController);

    /**
     * @brief 初始化子系统并同步默认项目配置
     * @param Collection 子系统依赖收集器
     */
    void Initialize(FSubsystemCollectionBase& Collection) override;

    /**
     * @brief 反初始化子系统并清理已应用引擎状态与适配器
     */
    void Deinitialize() override;

    /**
     * @brief 玩家控制器重建或切换回调（自动重放活跃 IMC 栈与输入模式）
     * @param NewPlayerController 新的玩家控制器指针
     */
    void PlayerControllerChanged(APlayerController* NewPlayerController) override;

    /**
     * @brief 申请 IMC 上下文租约（C++ RAII 令牌方式）
     * @param Context 目标输入映射上下文资产
     * @param Layer 语义层级
     * @param SubPriority 同层偏移优先级
     * @param DebugOwner 诊断来源名称
     * @return 值语义 RAII 令牌
     */
    [[nodiscard]] FInputContextToken AcquireContext(
        UInputMappingContext* Context,
        EGameInputContextLayer Layer = EGameInputContextLayer::BaseGameplay,
        int32 SubPriority = 0,
        FName DebugOwner = NAME_None
    );

    /**
     * @brief 为蓝图宿主对象申请 IMC 租约（宿主销毁 GC 回收时自动兜底释放）
     * @param Owner 宿主对象（如 UUserWidget 或 Actor）
     * @param Context 目标输入映射上下文资产
     * @param Layer 语义层级
     * @param SubPriority 同层偏移优先级
     * @param DebugOwner 诊断来源名称
     * @return 蓝图句柄包装
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Context")
    FGameInputBlueprintHandle AcquireContextForOwner(
        UObject* Owner,
        UInputMappingContext* Context,
        EGameInputContextLayer Layer = EGameInputContextLayer::BaseGameplay,
        int32 SubPriority = 0,
        FName DebugOwner = NAME_None
    );

    /**
     * @brief 申请层屏障挂起指定语义层及以下全部 IMC（C++ RAII 令牌方式）
     * @param MaxBlockedLayer 被屏蔽的最高语义层级
     * @return 层屏障 RAII 令牌
     */
    [[nodiscard]] FInputLayerSuspendToken SuspendLayersUpTo(EGameInputContextLayer MaxBlockedLayer);

    /**
     * @brief 为蓝图宿主对象申请层屏障挂起
     * @param Owner 宿主对象
     * @param MaxBlockedLayer 被屏蔽的最高语义层级
     * @return 蓝图句柄包装
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Context")
    FGameInputBlueprintHandle SuspendLayersUpToForOwner(
        UObject* Owner,
        EGameInputContextLayer MaxBlockedLayer
    );

    /**
     * @brief 申请输入模式与光标租约（C++ RAII 令牌方式）
     * @param Desc 输入模式描述与仲裁优先级
     * @return 输入模式 RAII 令牌
     */
    [[nodiscard]] FInputModeToken AcquireInputMode(const FGameInputModeDesc& Desc);

    /**
     * @brief 为蓝图宿主对象申请输入模式租约（宿主销毁时自动兜底释放）
     * @param Owner 宿主对象
     * @param Desc 输入模式描述
     * @return 蓝图句柄包装
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Mode")
    FGameInputBlueprintHandle AcquireInputModeForOwner(UObject* Owner, const FGameInputModeDesc& Desc);

    /**
     * @brief 统一按蓝图句柄内置类型释放对应输入租约（幂等安全）
     * @param Handle 蓝图通用输入租约句柄包装
     * @return 成功释放活跃租约返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Handle")
    bool ReleaseBlueprintHandle(const FGameInputBlueprintHandle& Handle);

    /**
     * @brief 开启输入状态批量事务（可嵌套，暂缓引擎同步直至最外层提交）
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|System")
    void BeginInputBatch();

    /**
     * @brief 结束输入状态批量事务（最外层退出时一次性同步上下文与模式至引擎）
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|System")
    void EndInputBatch();

    /**
     * @brief 设置无活跃模式租约时的基础回落状态
     * @param InBaseState 基础回落输入模式状态
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Mode")
    void SetBaseInputMode(const FGameInputModeState& InBaseState);

    /**
     * @brief 运行期覆写当前玩家使用的模式驱动适配器
     * @param InDriver 目标模式驱动类型
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Mode")
    void SetModeDriverOverride(EGameInputModeDriver InDriver);

    /**
     * @brief 获取当前实际使用的模式驱动适配器类型
     * @return 模式驱动枚举
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    EGameInputModeDriver GetActiveModeDriver() const noexcept {
        return ActiveModeDriver;
    }

    /**
     * @brief 查询当前仲裁合成后的输入模式状态
     * @return 输入模式状态
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Mode")
    FGameInputModeState GetCurrentModeState() const;

    /**
     * @brief 获取当前活跃输入设备大类
     * @return 设备大类枚举
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    EGameInputDeviceType GetActiveDeviceType() const noexcept {
        return DeviceTracker.GetActiveDeviceType();
    }

    /**
     * @brief 获取当前活跃手柄外观家族
     * @return 手柄家族枚举
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    EGameGamepadFamily GetActiveGamepadFamily() const noexcept {
        return DeviceTracker.GetActiveGamepadFamily();
    }

    /**
     * @brief 查询指定动作当前映射到玩家的物理按键列表（支持按当前活跃设备类型过滤）
     * @param Action 目标输入动作资产
     * @param bFilterByActiveDevice 是否仅返回匹配当前活跃设备类型的按键
     * @return 匹配的物理按键列表
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    TArray<FKey> QueryKeysForAction(const UInputAction* Action, bool bFilterByActiveDevice = true) const;

    /**
     * @brief 查询指定动作匹配当前活跃设备的首选物理按键（常用于 UI 图标显示）
     * @param Action 目标输入动作资产
     * @param bFilterByActiveDevice 是否按当前活跃设备类型过滤
     * @return 首选物理按键，未找到时返回无效 FKey
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    FKey QueryPrimaryKeyForAction(const UInputAction* Action, bool bFilterByActiveDevice = true) const;

    /**
     * @brief 按 ActionTag 从配置资产查询匹配当前活跃设备的首选物理按键
     * @param Config 输入 Tag 配置资产
     * @param ActionTag 动作语义标签
     * @param bFilterByActiveDevice 是否按当前活跃设备类型过滤
     * @return 首选物理按键，未找到时返回无效 FKey
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Device")
    FKey QueryPrimaryKeyForTag(
        const UGameInputConfig* Config,
        const FGameplayTag& ActionTag,
        bool bFilterByActiveDevice = true
    ) const;

    /**
     * @brief 投递物理设备事件至当前本地玩家的防抖状态机（支持外部单测直接驱动）
     * @param Event 纯数据输入事件
     * @return 触发了设备或家族切换返回 true
     */
    bool ProcessDeviceEvent(const FGameInputDeviceEvent& Event);

    /**
     * @brief 由外部系统（如 CommonUI）直接注入设备状态并触发变更通知
     * @param DeviceType 目标设备大类
     * @param GamepadFamily 目标手柄家族
     * @param ReasonName 诊断原因名称
     * @return 实际发生变更返回 true
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Device")
    bool InjectExternalDeviceState(
        EGameInputDeviceType DeviceType,
        EGameGamepadFamily GamepadFamily = EGameGamepadFamily::None,
        FName ReasonName = TEXT("External")
    );

    /**
     * @brief 主动将当前上下文栈与模式状态全量重放到引擎
     * @return 引擎子系统与 PlayerInput 可用并完成重放返回 Success，否则返回 Failure
     */
    TGameStatusResult<void> ReplayToEngine();

    /**
     * @brief 紧急清空全部瞬态租约、层屏蔽与模式状态并回落默认态（用于异常锁死兜底）
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Debug")
    void ForceResetAllTransientStates();

    /**
     * @brief 主动触发过期蓝图宿主弱引用巡检回收
     * @return 本次清理回收的失效租约数量
     */
    UFUNCTION(BlueprintCallable, Category = "GameInput|Debug")
    int32 CleanupExpiredOwnerLeases();

    /**
     * @brief 构建只读诊断快照（不修改引擎状态）
     * @return 诊断快照结构体
     */
    UFUNCTION(BlueprintPure, Category = "GameInput|Debug")
    FGameInputDebugSnapshot BuildDebugSnapshot() const;

    /**
     * @brief 原生输入模式变更委托（在 External 驱动模式下供外部桥接层订阅）
     */
    FOnGameInputModeStateChangedNative OnModeStateChangedNative;

    /**
     * @brief 蓝图输入模式变更委托
     */
    UPROPERTY(BlueprintAssignable, Category = "GameInput|Mode")
    FOnGameInputModeStateChanged OnModeStateChanged;

    /**
     * @brief 原生设备切换变更委托
     */
    FOnGameInputDeviceChangedNative OnInputDeviceChangedNative;

    /**
     * @brief 蓝图设备切换变更委托
     */
    UPROPERTY(BlueprintAssignable, Category = "GameInput|Device")
    FOnGameInputDeviceChanged OnInputDeviceChanged;

private:
    friend void Game::Input::Detail::ReleaseLease(UGameInputSubsystem* Subsystem, FInputContextHandle Handle);
    friend void Game::Input::Detail::ReleaseLease(UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle);
    friend void Game::Input::Detail::ReleaseLease(UGameInputSubsystem* Subsystem, FInputModeHandle Handle);
    friend bool Game::Input::Detail::IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputContextHandle Handle) noexcept;
    friend bool Game::Input::Detail::IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputLayerSuspendHandle Handle) noexcept;
    friend bool Game::Input::Detail::IsLeaseActive(const UGameInputSubsystem* Subsystem, FInputModeHandle Handle) noexcept;

    FInputContextHandle AcquireContextInternal(
        UInputMappingContext* Context,
        EGameInputContextLayer Layer,
        int32 SubPriority,
        FName DebugOwner
    );
    FInputLayerSuspendHandle AcquireLayerSuspendInternal(EGameInputContextLayer MaxBlockedLayer);
    FInputModeHandle AcquireInputModeInternal(const FGameInputModeDesc& Desc);

    bool ReleaseContextByHandle(FInputContextHandle Handle);
    bool ReleaseLayerSuspendByHandle(FInputLayerSuspendHandle Handle);
    bool ReleaseInputModeByHandle(FInputModeHandle Handle);

    void HandlePostGarbageCollect();
    void RequestSyncContexts();
    void RequestSyncMode(bool bForceReapply);
    void SyncContextsToEngine();
    void SyncModeToEngine(bool bForceReapply);
    void SchedulePendingReplayIfNeeded();
    void ClearPendingReplay();
    bool IsPrimaryLocalPlayer() const;
    UEnhancedInputLocalPlayerSubsystem* GetEnhancedInputSubsystem() const;
    void BroadcastDeviceChangedIfNeeded(bool bChanged);

private:
    UPROPERTY()
    TArray<TObjectPtr<UInputMappingContext>> ContextAssetTable;

    FInputContextStack ContextStack;
    FInputModeArbiter ModeArbiter;
    FInputDeviceTracker DeviceTracker;

    TSharedPtr<FInputContextEngineSync> ContextEngineSync;
    TSharedPtr<FPlayerControllerModeAdapter> PlayerControllerAdapter;
    TSharedPtr<FEnhancedInputModeAdapter> EnhancedInputAdapter;
    TSharedPtr<FInputOwnerLeaseRegistry> OwnerLeaseRegistry;

    FDelegateHandle PostGarbageCollectHandle;
    TWeakObjectPtr<UWorld> PendingReplayWorldWeak;
    FTimerHandle PendingReplayTimerHandle;

    int32 BatchDepth = 0;
    bool bBatchContextDirty = false;
    bool bBatchModeDirty = false;
    bool bBatchForceModeReapply = false;

    EGameInputModeDriver ActiveModeDriver = EGameInputModeDriver::PlayerController;
    bool bIgnorePressedKeysOnContextChange = true;
    bool bEnforceSplitScreenPlayerZeroCursorOnly = true;
    bool bSplitScreenCursorSuppressed = false;
};
