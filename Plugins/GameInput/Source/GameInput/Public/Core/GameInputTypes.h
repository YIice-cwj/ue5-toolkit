/**
 * @file GameInputTypes.h
 * @brief GameInput 核心枚举、强类型代际句柄、输入模式描述与调试快照定义
 */

#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineBaseTypes.h"
#include "GameplayTagContainer.h"
#include "Types/TGameHandle.h"

#include "GameInputTypes.generated.h"

/**
 * @brief 输入上下文租约代际句柄幻影标签
 */
struct FInputContextTag {};

/**
 * @brief 层屏蔽屏障代际句柄幻影标签
 */
struct FInputLayerSuspendTag {};

/**
 * @brief 输入模式租约代际句柄幻影标签
 */
struct FInputModeTag {};

/**
 * @brief 64 位输入上下文租约句柄
 */
using FInputContextHandle = TGameHandle<FInputContextTag>;

/**
 * @brief 64 位层屏蔽屏障句柄
 */
using FInputLayerSuspendHandle = TGameHandle<FInputLayerSuspendTag>;

/**
 * @brief 64 位输入模式租约句柄
 */
using FInputModeHandle = TGameHandle<FInputModeTag>;

/**
 * @brief 蓝图通用输入租约句柄所属类型标识（防止跨类型误释放）
 */
UENUM(BlueprintType)
enum class EGameInputHandleKind : uint8 {
    None         = 0 UMETA(DisplayName = "None"),
    Context      = 1 UMETA(DisplayName = "Context"),
    LayerSuspend = 2 UMETA(DisplayName = "Layer Suspend"),
    Mode         = 3 UMETA(DisplayName = "Mode")
};

/**
 * @brief 面向蓝图脚本的通用输入租约句柄包装
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputBlueprintHandle {
    GENERATED_BODY()

    /**
     * @brief 打包的 64 位代际句柄原始值（0 表示无效）
     */
    UPROPERTY(BlueprintReadOnly, Category = "GameInput|Handle")
    int64 PackedHandle = 0;

    /**
     * @brief 句柄所属租约种类
     */
    UPROPERTY(BlueprintReadOnly, Category = "GameInput|Handle")
    EGameInputHandleKind HandleKind = EGameInputHandleKind::None;

    /**
     * @brief 检查当前蓝图句柄是否有效
     * @return 有效返回 true
     */
    [[nodiscard]] bool IsValid() const noexcept {
        return PackedHandle != 0 && HandleKind != EGameInputHandleKind::None;
    }

    /**
     * @brief 从 64 位无符号强类型句柄打包构造蓝图句柄
     * @param InPacked 打包整数值
     * @param InKind 句柄所属类型
     * @return 蓝图句柄包装
     */
    [[nodiscard]] static FGameInputBlueprintHandle FromPacked(
        uint64 InPacked,
        EGameInputHandleKind InKind
    ) noexcept {
        FGameInputBlueprintHandle Out;
        Out.PackedHandle = static_cast<int64>(InPacked);
        Out.HandleKind = InKind;
        return Out;
    }

    /**
     * @brief 还原为 64 位无符号整数
     * @return 无符号打包整数
     */
    [[nodiscard]] uint64 ToPacked() const noexcept {
        return static_cast<uint64>(PackedHandle);
    }
};

/**
 * @brief 语义化输入上下文层级（各档留有百级间隔以便自定义偏移）
 */
UENUM(BlueprintType)
enum class EGameInputContextLayer : uint8 {
    BaseGameplay       = 0 UMETA(DisplayName = "Base Gameplay"),
    LocomotionOverride = 1 UMETA(DisplayName = "Locomotion Override"),
    CombatOverride     = 2 UMETA(DisplayName = "Combat Override"),
    UIMenu             = 3 UMETA(DisplayName = "UI Menu"),
    ModalDialog        = 4 UMETA(DisplayName = "Modal Dialog"),
    SystemOverlay      = 5 UMETA(DisplayName = "System Overlay")
};

/**
 * @brief 将语义层枚举映射为整数基础优先级
 * @param Layer 语义层级枚举
 * @return 对应整数优先级
 */
[[nodiscard]] constexpr int32 ToInputContextLayerPriority(EGameInputContextLayer Layer) noexcept {
    switch (Layer) {
        case EGameInputContextLayer::BaseGameplay:       return 0;
        case EGameInputContextLayer::LocomotionOverride: return 100;
        case EGameInputContextLayer::CombatOverride:     return 200;
        case EGameInputContextLayer::UIMenu:             return 300;
        case EGameInputContextLayer::ModalDialog:        return 400;
        case EGameInputContextLayer::SystemOverlay:      return 500;
        default:                                         return 0;
    }
}

/**
 * @brief 玩家交互输入模式枚举
 */
UENUM(BlueprintType)
enum class EGameInputMode : uint8 {
    GameOnly  UMETA(DisplayName = "Game Only"),
    GameAndUI UMETA(DisplayName = "Game And UI"),
    UIOnly    UMETA(DisplayName = "UI Only")
};

/**
 * @brief 输入模式实际下发驱动适配器类型（单一 Owner 隔离）
 */
UENUM(BlueprintType)
enum class EGameInputModeDriver : uint8 {
    PlayerController  UMETA(DisplayName = "Player Controller"),
    EnhancedInputTags UMETA(DisplayName = "Enhanced Input Tags"),
    External          UMETA(DisplayName = "External (CommonUI / Custom)")
};

/**
 * @brief 输入动作绑定与自动缓冲触发阶段位掩码（与 ETriggerEvent 位序一致）
 */
UENUM(BlueprintType, meta = (Bitflags, UseEnumValuesAsMaskValuesInEditor = "true"))
enum class EGameInputTriggerEventMask : uint8 {
    None      = 0 UMETA(Hidden),
    Triggered = 1 << 0 UMETA(DisplayName = "Triggered"),
    Started   = 1 << 1 UMETA(DisplayName = "Started"),
    Ongoing   = 1 << 2 UMETA(DisplayName = "Ongoing"),
    Canceled  = 1 << 3 UMETA(DisplayName = "Canceled"),
    Completed = 1 << 4 UMETA(DisplayName = "Completed")
};
ENUM_CLASS_FLAGS(EGameInputTriggerEventMask)

/**
 * @brief 输入缓冲时钟类型
 */
UENUM(BlueprintType)
enum class EGameInputClockMode : uint8 {
    RealTime  UMETA(DisplayName = "Real Time (Hitstop Immune)"),
    WorldTime UMETA(DisplayName = "World Time")
};

/**
 * @brief 物理输入设备大类
 */
UENUM(BlueprintType)
enum class EGameInputDeviceType : uint8 {
    Unknown       UMETA(DisplayName = "Unknown"),
    KeyboardMouse UMETA(DisplayName = "Keyboard & Mouse"),
    Gamepad       UMETA(DisplayName = "Gamepad"),
    Touch         UMETA(DisplayName = "Touch")
};

/**
 * @brief 手柄外观家族（用于 UI 按键图标匹配）
 */
UENUM(BlueprintType)
enum class EGameGamepadFamily : uint8 {
    None        UMETA(DisplayName = "None"),
    Generic     UMETA(DisplayName = "Generic"),
    Xbox        UMETA(DisplayName = "Xbox"),
    PlayStation UMETA(DisplayName = "PlayStation"),
    Switch      UMETA(DisplayName = "Nintendo Switch")
};

/**
 * @brief 仲裁后的纯数据输入模式生效状态
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputModeState {
    GENERATED_BODY()

    /**
     * @brief 当前生效输入模式
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    EGameInputMode Mode = EGameInputMode::GameOnly;

    /**
     * @brief 是否显示鼠标光标
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    bool bShowMouseCursor = false;

    /**
     * @brief 鼠标视口锁定策略
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    EMouseLockMode MouseLockMode = EMouseLockMode::LockAlways;

    /**
     * @brief 鼠标捕获期间是否隐藏光标
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    bool bHideCursorDuringCapture = true;

    /**
     * @brief 是否忽略移动输入
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    bool bIgnoreMoveInput = false;

    /**
     * @brief 是否忽略视角旋转输入
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    bool bIgnoreLookInput = false;

    /**
     * @brief 同步给 EnhancedInput 的输入模式标签集合
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    FGameplayTagContainer ModeTags;

    /**
     * @brief 相等性比较运算符
     * @param Other 对照状态
     * @return 全部状态字段一致返回 true
     */
    [[nodiscard]] bool operator==(const FGameInputModeState& Other) const = default;
};

/**
 * @brief 向输入模式仲裁器提交的租约请求描述
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputModeDesc {
    GENERATED_BODY()

    /**
     * @brief 期望输入模式状态
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    FGameInputModeState State;

    /**
     * @brief 仲裁优先级（数值越高越优先；同优先级后进先出）
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    int32 Priority = 0;

    /**
     * @brief 诊断来源标识名称
     */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "GameInput|Mode")
    FName DebugOwnerName = NAME_None;

    /**
     * @brief 构造纯游戏模式描述（隐藏并锁定光标）
     * @param InPriority 仲裁优先级
     * @param InDebugOwner 诊断来源名称
     * @return 纯游戏模式描述
     */
    [[nodiscard]] static FGameInputModeDesc GameOnly(int32 InPriority = 0, FName InDebugOwner = NAME_None) {
        FGameInputModeDesc Desc;
        Desc.State.Mode = EGameInputMode::GameOnly;
        Desc.State.bShowMouseCursor = false;
        Desc.State.MouseLockMode = EMouseLockMode::LockAlways;
        Desc.State.bHideCursorDuringCapture = true;
        Desc.Priority = InPriority;
        Desc.DebugOwnerName = InDebugOwner;
        return Desc;
    }

    /**
     * @brief 构造游戏与界面共存模式描述（默认显示光标且不锁定视口）
     * @param InPriority 仲裁优先级
     * @param InDebugOwner 诊断来源名称
     * @return 共存模式描述
     */
    [[nodiscard]] static FGameInputModeDesc GameAndUI(int32 InPriority = 300, FName InDebugOwner = NAME_None) {
        FGameInputModeDesc Desc;
        Desc.State.Mode = EGameInputMode::GameAndUI;
        Desc.State.bShowMouseCursor = true;
        Desc.State.MouseLockMode = EMouseLockMode::DoNotLock;
        Desc.State.bHideCursorDuringCapture = false;
        Desc.Priority = InPriority;
        Desc.DebugOwnerName = InDebugOwner;
        return Desc;
    }

    /**
     * @brief 构造纯界面模式描述（显示光标并阻断移动与视角输入）
     * @param InPriority 仲裁优先级
     * @param InDebugOwner 诊断来源名称
     * @return 纯界面模式描述
     */
    [[nodiscard]] static FGameInputModeDesc UIOnly(int32 InPriority = 400, FName InDebugOwner = NAME_None) {
        FGameInputModeDesc Desc;
        Desc.State.Mode = EGameInputMode::UIOnly;
        Desc.State.bShowMouseCursor = true;
        Desc.State.MouseLockMode = EMouseLockMode::DoNotLock;
        Desc.State.bHideCursorDuringCapture = false;
        Desc.State.bIgnoreMoveInput = true;
        Desc.State.bIgnoreLookInput = true;
        Desc.Priority = InPriority;
        Desc.DebugOwnerName = InDebugOwner;
        return Desc;
    }

    /**
     * @brief 构造过场动画屏蔽模式描述（隐藏光标并忽略移动与视角输入）
     * @param InPriority 仲裁优先级
     * @param InDebugOwner 诊断来源名称
     * @return 过场模式描述
     */
    [[nodiscard]] static FGameInputModeDesc Cinematic(int32 InPriority = 450, FName InDebugOwner = NAME_None) {
        FGameInputModeDesc Desc;
        Desc.State.Mode = EGameInputMode::GameOnly;
        Desc.State.bShowMouseCursor = false;
        Desc.State.MouseLockMode = EMouseLockMode::LockAlways;
        Desc.State.bHideCursorDuringCapture = true;
        Desc.State.bIgnoreMoveInput = true;
        Desc.State.bIgnoreLookInput = true;
        Desc.Priority = InPriority;
        Desc.DebugOwnerName = InDebugOwner;
        return Desc;
    }
};

/**
 * @brief 单个输入上下文在调试快照中的聚合条目
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputContextDebugEntry {
    GENERATED_BODY()

    /**
     * @brief 映射上下文资产名称
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    FName ContextName = NAME_None;

    /**
     * @brief 当前最高有效优先级
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 EffectivePriority = 0;

    /**
     * @brief 未被层屏障屏蔽的活跃引用数
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 ActiveRefCount = 0;

    /**
     * @brief 该上下文登记的总引用数（含被屏蔽租约）
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 TotalRefCount = 0;

    /**
     * @brief 当前是否处于层屏障整体挂起状态
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    bool bSuspended = false;

    /**
     * @brief 当前主导该上下文的来源标识
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    FName TopDebugOwner = NAME_None;
};

/**
 * @brief GameInput 本地玩家子系统只读诊断快照
 */
USTRUCT(BlueprintType)
struct GAMEINPUT_API FGameInputDebugSnapshot {
    GENERATED_BODY()

    /**
     * @brief 当前生效的模式驱动适配器
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    EGameInputModeDriver ActiveModeDriver = EGameInputModeDriver::PlayerController;

    /**
     * @brief 当前合成后的输入模式状态
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    FGameInputModeState EffectiveModeState;

    /**
     * @brief 活跃输入模式租约数量
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 ActiveModeLeaseCount = 0;

    /**
     * @brief 已失效但尚未回收的蓝图宿主租约数量
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 ExpiredOwnerLeaseCount = 0;

    /**
     * @brief 分屏非 Player 0 的光标显示请求是否被视口约束抑制
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    bool bSplitScreenCursorSuppressed = false;

    /**
     * @brief 是否存在激活中的层屏障挂起
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    bool bHasLayerSuspend = false;

    /**
     * @brief 当前最高被屏蔽的层优先级阈值
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    int32 MaxSuspendedLayerPriority = 0;

    /**
     * @brief 活跃输入上下文聚合明细
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    TArray<FGameInputContextDebugEntry> ActiveContexts;

    /**
     * @brief 当前活跃输入设备类型
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    EGameInputDeviceType ActiveDeviceType = EGameInputDeviceType::Unknown;

    /**
     * @brief 当前手柄外观家族
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    EGameGamepadFamily ActiveGamepadFamily = EGameGamepadFamily::None;

    /**
     * @brief 最近一次设备切换原因
     */
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GameInput|Debug")
    FName LastDeviceSwitchReason = NAME_None;
};

/**
 * @brief 输入模式仲裁结果变更原生多播委托
 * @param NewState 新的合成模式状态
 */
DECLARE_MULTICAST_DELEGATE_OneParam(FOnGameInputModeStateChangedNative, const FGameInputModeState&);

/**
 * @brief 输入模式仲裁结果变更动态多播委托
 * @param NewState 新的合成模式状态
 */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnGameInputModeStateChanged, const FGameInputModeState&, NewState);

/**
 * @brief 活跃输入设备变更原生多播委托
 * @param NewDevice 新设备大类
 * @param NewGamepadFamily 新手柄家族
 */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnGameInputDeviceChangedNative, EGameInputDeviceType, EGameGamepadFamily);

/**
 * @brief 活跃输入设备变更动态多播委托
 * @param NewDevice 新设备大类
 * @param NewGamepadFamily 新手柄家族
 */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
    FOnGameInputDeviceChanged,
    EGameInputDeviceType,
    NewDevice,
    EGameGamepadFamily,
    NewGamepadFamily
);
