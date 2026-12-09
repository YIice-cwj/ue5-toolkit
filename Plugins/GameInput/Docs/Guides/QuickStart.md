# GameInput 快速入门

## 1. 适配不同 UI 路线

在 `Project Settings -> Game -> Game Input`（`UGameInputSettings`）中按项目路线选择配置：

- **纯 UMG / Slate 自研项目（默认）**：
  - `ModeDriver = PlayerController`
  - `bEnableDevicePreprocessor = true`
- **引入 CommonUI 的项目**：
  - `ModeDriver = External`（将 `OnModeStateChanged` 交由外层桥接层或仅使用 IMC 栈与缓冲能力）
  - `bEnableDevicePreprocessor = false`（收到 `UCommonInputSubsystem::OnInputMethodChanged` 后调用 `UGameInputSubsystem::InjectExternalDeviceState` 同步设备态）

## 2. 蓝图防泄漏使用约定

1. 打开面板时调用 `AcquireContextForOwner` / `AcquireInputModeForOwner`（传入 `Self` 作为 `Owner`）。
2. 关闭面板或 `NativeDestruct` 时统一调用 `ReleaseBlueprintHandle` 释放句柄。
3. 若面板异常销毁忘记释放，`Owner` 被 GC 回收后子系统会在 `PostGarbageCollect` 自动清理失效租约；极端卡死场景可调用 `ForceResetAllTransientStates` 一键恢复。

## 3. 避免重复绑定与抖动陷阱

- `UGameInputBinderComponent` 不在 `BeginPlay` 中猜测查找输入组件。请在 `APawn::SetupPlayerInputComponent` 显式调用 `BindToInputComponent(EnhancedInput, Config)`，并在 `UnPossessed` 中调用 `HandleUnPossess()` 同步清除旧绑定与残余缓冲。
- 在同一帧连续申请或释放多项上下文与输入模式时，使用 `FScopedInputBatch`（或蓝图 `BeginInputBatch` / `EndInputBatch`）合并刷新，避免中间态抖动与重复重建映射。
