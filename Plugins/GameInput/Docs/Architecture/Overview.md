# GameInput 架构概览

> **层级**：Level 2 · **适用引擎**：UE 5.1~5.8 · **设计哲学**：纯 C++ 策略内核 + 可插拔引擎适配器

## 1. 分层结构

1. **纯 C++ 策略内核（无 `UWorld` / Slate / `UObject*` 依赖）**
   - `FInputContextStack`：基于 GameCore `TSlotMap` 维护 64 位代际句柄租约，按 `ContextKey` 自持引用计数聚合优先级，并支持重叠层屏障挂起（`SuspendLayersUpTo`）。
   - `FInputModeArbiter`：基于 GameCore `TSlotMap` 存储模式租约，按优先级降序、同级后进先出（LIFO）计算唯一 `FGameInputModeState`，并通过 Dirty Diff 抑制无效下发。
   - `FInputDeviceTracker`：纯事件状态机，集成模拟轴死区、鼠标累计位移阈值与衰减窗口、以及切换冷却防抖。
   - `FInputBufferQueue`：使用内联固定容量容器的独立缓冲工具，支持 `ConsumeAction` 精确消费、`ConsumeBestAction` 优先级消费、基于单调序号的跨时钟稳定淘汰及 `RealTime` / `WorldTime` 双模时钟。
2. **生命周期宿主与事务层**
   - `UGameInputSubsystem`（`ULocalPlayerSubsystem`）：编排本地玩家上下文栈、模式仲裁、活跃设备按键查询与批量事务（`FScopedInputBatch`），委托私有 `FInputContextEngineSync` 管理资产槽位复用及 EnhancedInput 引擎差量同步，委托私有 `FInputOwnerLeaseRegistry` 追踪蓝图宿主弱引用并挂钩 GC 自动回收，在 `PlayerControllerChanged` 后无损重放状态（含 UE 5.8 模式标签延迟重放）。
   - `UGameInputDeviceSubsystem`（`UGameInstanceSubsystem`）：持有全局唯一 Slate `IInputProcessor`，按 `SlateUser` 索引（无 Slate 环境回退 `ControllerId`）与当前聚焦/悬停视口隔离分屏及多 PIE 窗口输入。
   - `UGameInputBinderComponent`（`UActorComponent`）与 `FGameInputBindingUtils`：与 `Pawn` / `Character` 同生共死，在 `SetupPlayerInputComponent` 按 `UGameInputConfig` 位掩码显式绑定并清理旧绑定句柄；无组件场景可使用纯 C++ 工具类 `FGameInputBindingUtils`。
   - RAII 令牌模板：`Core/TGameInputLeaseToken.h` 统一实现 `TGameInputLeaseToken<THandle>`，并导出 `FInputContextToken`、`FInputLayerSuspendToken`、`FInputModeToken` 三类只移值语义租约令牌，析构自动归还子系统。
3. **可插拔私有模式适配器**
   - `FPlayerControllerModeAdapter`：默认驱动，负责差量下发 `APlayerController::SetInputMode`、`SetShowMouseCursor`（强制分屏仅 Player 0 控制光标）及忽略输入边沿。
   - `FEnhancedInputModeAdapter`：差量同步 `FGameInputModeState::ModeTags` 到 EnhancedInput 输入模式标签通道，并在重放时失效缓存保证标签不丢失。
   - `External` 模式：停止直接修改控制器状态，仅通过 `OnModeStateChanged` 委托向外输出仲裁结果，用于与 `CommonUI` 共存。
