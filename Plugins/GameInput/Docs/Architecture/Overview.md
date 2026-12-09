# GameInput 架构概览

> **层级**：Level 2 · **适用引擎**：UE 5.1~5.8 · **设计哲学**：纯 C++ 策略内核 + 可插拔引擎适配器

## 1. 分层结构

1. **纯 C++ 策略内核（无 `UWorld` / Slate / `UObject*` 依赖）**
   - `FInputContextStack`：基于 64 位代际句柄维护租约，按 `ContextKey` 自持引用计数聚合优先级，并支持重叠层屏障挂起（`SuspendLayersUpTo`）。
   - `FInputModeArbiter`：按优先级降序、同级后进先出（LIFO）计算唯一 `FGameInputModeState`，并通过 Dirty Diff 抑制无效下发。
   - `FInputDeviceTracker`：纯事件状态机，集成模拟轴死区、鼠标累计位移阈值与切换冷却防抖。
   - `FInputBufferQueue`：使用内联固定容量容器的独立缓冲工具，支持 `ConsumeAction` 精确消费、`ConsumeBestAction` 优先级消费、低优先级→最旧淘汰及 `RealTime` / `WorldTime` 双模时钟。
2. **生命周期宿主层**
   - `UGameInputSubsystem`（`ULocalPlayerSubsystem`）：管理本地玩家的上下文栈、模式仲裁与蓝图宿主弱引用清理，并在 `PlayerControllerChanged` 后无损重放状态。
   - `UGameInputDeviceSubsystem`（`UGameInstanceSubsystem`）：持有全局唯一 Slate `IInputProcessor`，按 `SlateUser` 索引与当前聚焦视口隔离分屏及多 PIE 窗口输入。
   - `UGameInputBinderComponent`（`UActorComponent`）：与 `Pawn` / `Character` 同生共死，在 `SetupPlayerInputComponent` 显式绑定 `UGameInputConfig` 并清理旧绑定句柄。
3. **可插拔私有模式适配器**
   - `FPlayerControllerModeAdapter`：默认驱动，负责 `APlayerController::SetInputMode`、`SetShowMouseCursor`（强制分屏仅 Player 0 控制光标）及忽略输入边沿。
   - `FEnhancedInputModeAdapter`：差量同步 `FGameInputModeState::ModeTags` 到 EnhancedInput 输入模式标签通道。
   - `External` 模式：停止直接修改控制器状态，仅通过 `OnModeStateChanged` 委托向外输出仲裁结果，用于与 `CommonUI` 共存。
