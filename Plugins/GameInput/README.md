# GameInput

> **一句话**：面向 UE5 Enhanced Input 的 LocalPlayer 输入编排层与纯 C++ 组合式输入工具集——提供 IMC 分层栈、可插拔输入模式仲裁、分屏/多 PIE 设备感知、Pawn 级动作缓冲与零侵入 Tag 绑定。
> **版本** v1.0.0 · **引擎** UE 5.1~5.8 · **层级** Level 2 · **直接依赖** GameCore（公开）· GameLogging（私有）

## 30 秒速览

- **解决什么问题**：把 UE5 `EnhancedInput` 项目中反复手写且易错的生命周期管理收敛为正交组件——切图/重建控制器后的 IMC 无损重放、多面板光标/模式仲裁、CommonUI 共存隔离、防漂移设备感知、顿帧免疫输入缓冲、活跃设备按键查询，以及无需继承 `PlayerController` / `UEnhancedInputComponent` 的 Tag 路由。
- **核心能力**
  - `UGameInputSubsystem` + `FInputContextStack`：基于 GameCore `TSlotMap` 的语义层级 IMC 栈、自持引用计数聚合、层屏障整体挂起（`SuspendLayersUpTo`）、批量事务（`FScopedInputBatch`）、切图后 `PlayerControllerChanged` 自动重放与值语义 RAII 令牌。
  - `FInputModeArbiter` + 三选一 `EGameInputModeDriver` 适配器：默认 `PlayerController`（含 Player 0 分屏光标约束）、`EnhancedInputTags`（5.8 通道标签）、`External`（无冲突兼容 CommonUI）。
  - `UGameInputDeviceSubsystem` + `FInputDeviceTracker`：GameInstance 单例 Slate 预处理器，按 `SlateUser` 索引与 PIE 视口归属隔离，带死区、累计位移衰减与冷却防抖，并支持 `QueryPrimaryKeyForAction` / `QueryPrimaryKeyForTag` 查询活跃设备按键。
  - `FInputBufferQueue`：独立纯 C++ 零堆分配输入缓冲队列，保留按下瞬间 `FInputActionValue`，支持 `ConsumeAction` 精确消费、`ConsumeBestAction` 优先级消费与 `RealTime` 顿帧免疫时钟。
  - `UGameInputConfig` + `UGameInputBinderComponent` / `FGameInputBindingUtils`：组合式 `GameplayTag` 绑定，支持触发事件位掩码配置与编辑器资产校验，在 `SetupPlayerInputComponent` 显式重绑并自动清理旧句柄。
- **什么时候用**：需要统一管理 Gameplay / UI 层级上下文与输入模式、需要动作游戏输入缓冲、需要键鼠/手柄图标自动切换，或希望无缝兼容纯 UMG 与 CommonUI。
- **什么时候不用**：无需跨面板仲裁与切图重放的极简原型可直接调用原生 `UEnhancedInputLocalPlayerSubsystem`；UI 控件树内部焦点导航由上层 UI 框架负责。

## 快速开始

### 1. 引入模块

```csharp
PublicDependencyModuleNames.AddRange(new string[] {
    "Core",
    "CoreUObject",
    "Engine",
    "GameplayTags",
    "EnhancedInput",
    "GameCore",
    "GameInput",
});
```

按 IWYU 原则按需包含子域头文件（如 `#include "System/UGameInputSubsystem.h"`、`#include "System/FScopedInputBatch.h"`、`#include "Binding/UGameInputBinderComponent.h"`）。

### 2. IMC 上下文栈、批量事务与输入模式仲裁

```cpp
#include "System/FScopedInputBatch.h"
#include "System/UGameInputSubsystem.h"

void AMyPlayerController::OpenMenuPanel(UInputMappingContext* MenuIMC) {
    if (UGameInputSubsystem* InputSub = UGameInputSubsystem::GetFromController(this)) {
        FScopedInputBatch Batch(InputSub);
        MenuContextToken = InputSub->AcquireContext(MenuIMC, EGameInputContextLayer::UIMenu, 0, TEXT("MenuPanel"));
        MenuModeToken = InputSub->AcquireInputMode(FGameInputModeDesc::GameAndUI(300, TEXT("MenuPanel")));
    }
}

void AMyPlayerController::CloseMenuPanel() {
    MenuModeToken.Release();
    MenuContextToken.Release();
}
```

### 3. 组合式 Tag 绑定与 Pawn 级输入缓冲

```cpp
#include "Binding/UGameInputBinderComponent.h"

void AMyCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) {
    Super::SetupPlayerInputComponent(PlayerInputComponent);

    if (UEnhancedInputComponent* EnhancedInput = Cast<UEnhancedInputComponent>(PlayerInputComponent)) {
        InputBinderComponent->BindToInputComponent(EnhancedInput, InputConfig);
    }
}

void AMyCharacter::OnCancelWindowOpened(const FGameplayTagContainer& CancelableTags) {
    FBufferedInputEntry Entry;
    if (InputBinderComponent->ConsumeBestBufferedAction(CancelableTags, Entry)) {
        TriggerBufferedAbility(Entry.ActionTag, Entry.ActionValue);
    }
}
```

## 更多文档

- [架构概览](Docs/Architecture/Overview.md)
- [快速入门指南](Docs/Guides/QuickStart.md)
