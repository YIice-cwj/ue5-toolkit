# GameCore 性能计时与服务定位 API 参考

> **一句话**：高精度 RAII CPU 计时、固定窗口滑动平均、纯 C++ 线程安全服务定位器与模块关停排空的公共 API。
> **头文件**：`Profiling/FScopedCpuTimer.h`、`Profiling/FCpuStopwatch.h`、`Profiling/FNullScopedCpuTimer.h`、`Profiling/TMovingAverageSampler.h`、`Service/FGameServiceLocator.h` · **线程**：计时器与采样器非线程安全；`FGameServiceLocator` 由 `FRWLock` 保护，可多线程解析 · **失败语义**：`Resolve` 未注册或类型指纹不匹配返回 `nullptr`；`ResolveRequired` 断言；计时与采样无失败路径

## 30 秒速览

- **计时**：`FCpuStopwatch` 提供 8 字节纯硬件周期秒表（无闭包开销）；`FScopedCpuTimer` 在其基础上增加作用域析构回调；`GAME_SCOPED_CPU_TIMER` 在 `GAME_ENABLE_CPU_PROFILER == 0`（Shipping）时降级为零开销 `FNullScopedCpuTimer` 桩，确保作用域内对计时变量的查询调用仍可无警告编译通过。
- **平滑统计**：`TMovingAverageSampler<WindowSize>` 用固定栈数组维护滑动平均与历史极值。
- **服务定位**：`FGameServiceLocator` 以 64 位编译期类型指纹寻址，零 RTTI / 零反射 / 零 UObject 依赖，支持类型单例与 `FName` 具名服务双寻址。
- **类型守卫**：具名服务在 `Resolve` 时校验类型指纹，不匹配返回 `nullptr` 并输出 `LogGameCoreService` 警告。
- **关停顺序**：`FGameCoreModule::ShutdownModule` 按严格 LIFO 逆序移除 `OnEndFrame` 帧刮擦回调、取消排队任务、排空在飞任务（1.0 秒超时）、关闭线程 runner 追踪表、释放线程局部帧刮擦池、并依次关闭监听总线、服务定位器与配置注册表。

## API 速查

| 接口 | 用途 | 关键约束 |
| :--- | :--- | :--- |
| `FCpuStopwatch` | 8 字节零分配硬件周期秒表 | 无闭包开销，适合高频组合复用 |
| `FScopedCpuTimer` | RAII 高精度 CPU 计时，析构时回调微秒耗时 | 非线程安全；回调仅析构触发一次；不可复制 |
| `GAME_SCOPED_CPU_TIMER` | 作用域计时宏 | `GAME_ENABLE_CPU_PROFILER` 关闭（Shipping）时降级为 `FNullScopedCpuTimer` 零开销桩 |
| `FScopedCpuTimer::GetElapsedMicroseconds` | 读取自构造或 `Reset()` 起的流逝微秒 | 非线程安全，实例不可跨线程共享 |
| `TMovingAverageSampler::AddSample` | 追加采样并维护滑动窗口 | 非线程安全；窗口满后覆写最旧项 |
| `TMovingAverageSampler::GetAverage` | 当前窗口算术平均 | 无采样返回 `0.0` |
| `TMovingAverageSampler::GetMin` / `GetMax` | 返回历史极值 | 是自上次 `Reset()` 的历史极值，非当前窗口极值 |
| `FGameServiceLocator::RegisterService` | 注册类型单例或 `FName` 具名服务 | 持写锁；同键覆盖；`NAME_None` 走类型单例 |
| `FGameServiceLocator::Resolve` | 解析服务共享指针 | 持读锁；未注册或类型指纹不匹配返回 `nullptr` |
| `FGameServiceLocator::ResolveRequired` | 解析系统关键依赖 | 未注册触发 `checkf`，仅用于不可恢复路径 |
| `FGameCoreModule::ShutdownModule` | 模块关停排空 | 摘除帧末委托→取消→1.0秒排空→关停Runner→释放帧池→关闭总线/定位器/配置 |

## CPU 计时 `FScopedCpuTimer` / `FCpuStopwatch`

头文件：`#include "Profiling/FScopedCpuTimer.h"`、`#include "Profiling/FCpuStopwatch.h"`、`#include "Profiling/FNullScopedCpuTimer.h"`

```cpp
class FCpuStopwatch {
public:
    FCpuStopwatch() noexcept;
    [[nodiscard]] uint64 GetElapsedCycles() const noexcept;
    [[nodiscard]] double GetElapsedSeconds() const noexcept;
    [[nodiscard]] double GetElapsedMilliseconds() const noexcept;
    [[nodiscard]] double GetElapsedMicroseconds() const noexcept;
    [[nodiscard]] uint64 GetStartCycles() const noexcept;
    void Reset() noexcept;
};

class FScopedCpuTimer {
public:
    using FCompleteCallback = TFunction<void(double ElapsedMicroseconds)>;

    FScopedCpuTimer() noexcept;
    explicit FScopedCpuTimer(FCompleteCallback InCallback) noexcept;

    [[nodiscard]] uint64 GetElapsedCycles() const noexcept;
    [[nodiscard]] double GetElapsedSeconds() const noexcept;
    [[nodiscard]] double GetElapsedMilliseconds() const noexcept;
    [[nodiscard]] double GetElapsedMicroseconds() const noexcept;
    [[nodiscard]] uint64 GetStartCycles() const noexcept;
    void Reset() noexcept;
};

#if GAME_ENABLE_CPU_PROFILER != 0
    #define GAME_SCOPED_CPU_TIMER(TimerName, ...) FScopedCpuTimer TimerName{__VA_ARGS__}
#else
    #define GAME_SCOPED_CPU_TIMER(TimerName, ...) [[maybe_unused]] FNullScopedCpuTimer TimerName{__VA_ARGS__}
#endif
```

| 接口 / 宏 | 说明 |
| :--- | :--- |
| `FCpuStopwatch` | 8 字节纯硬件周期秒表，零堆分配与零回调成员，供子系统及 `GameDebug` 的 `FScopedDebugStopwatch` 组合复用 |
| `FScopedCpuTimer()` | 仅启动计时，不注册回调 |
| `FScopedCpuTimer(Callback)` | 析构时调用回调，参数为微秒耗时 |
| `GetElapsedCycles` / `GetElapsedSeconds` / `GetElapsedMilliseconds` / `GetElapsedMicroseconds` | 读取自构造或 `Reset()` 起的流逝周期/时间 |
| `GetStartCycles` | 起始 `Cycles64` 计数值 |
| `Reset` | 将起始时间戳重置为当前时刻 |
| `GAME_SCOPED_CPU_TIMER(TimerName, ...)` | 展开为直接列表初始化 `FScopedCpuTimer TimerName{__VA_ARGS__}`（兼容零参计时与含逗号 Lambda 捕获）；宏关闭时展开为 `[[maybe_unused]] FNullScopedCpuTimer` 零开销桩 |

- **线程**：非线程安全，实例不应跨线程共享。
- **生命周期**：回调只在析构时触发一次；拷贝构造与拷贝赋值已删除，不可复制。
- **失败语义**：无失败路径；`Reset()` 不重置回调。
- **编译开关**：`GAME_ENABLE_CPU_PROFILER` 默认定义为 `(UE_BUILD_SHIPPING == 0)`，Shipping 构建下退化为空桩 `FNullScopedCpuTimer`，所有 `GetElapsed*()` 恒返回 `0`，回调实参被忽略且不触发。

```cpp
void PerformComplexCalculation() {
    GAME_SCOPED_CPU_TIMER(ScopeTimer, [](double ElapsedUs) {
        if (ElapsedUs > 500.0) {
            UE_LOG(LogTemp, Warning, TEXT("计算超时: %.2f us"), ElapsedUs);
        }
    });
}
```

## 滑动平均 `TMovingAverageSampler<WindowSize>`

头文件：`#include "Profiling/TMovingAverageSampler.h"`

```cpp
template <int32 WindowSize = 64>
class TMovingAverageSampler {
public:
    TMovingAverageSampler() noexcept;

    void AddSample(double SampleValue) noexcept;
    [[nodiscard]] double GetAverage() const noexcept;
    [[nodiscard]] double GetMin() const noexcept;
    [[nodiscard]] double GetMax() const noexcept;
    [[nodiscard]] int32 GetSampleCount() const noexcept;
    [[nodiscard]] bool IsEmpty() const noexcept;
    void Reset() noexcept;
    [[nodiscard]] static constexpr int32 GetCapacity() noexcept;
};
```

| 接口 | 说明 |
| :--- | :--- |
| `AddSample` | 追加一个采样；窗口未满时追加，满后覆写最旧项并维护 `RunningSum` |
| `GetAverage` | 当前窗口算术平均；无采样返回 `0.0` |
| `GetMin` / `GetMax` | 自上次 `Reset()` 以来的历史极值；无采样返回 `0.0` |
| `GetSampleCount` | 当前有效采样数，上限为 `WindowSize` |
| `GetCapacity` | 编译期窗口容量 |
| `Reset` | 清空采样、游标、累加和与极值 |

- **线程**：非线程安全，单线程持有或外部加锁。
- **复杂度**：常规路径均摊 O(1)；每写满一整圈额外执行一次 O(WindowSize) 求和重算，抑制浮点累计误差。
- **语义边界**：`GetMin` / `GetMax` 是历史极值，不是当前窗口内的极值；`WindowSize` 必须大于 0，否则编译期 `static_assert` 失败。

```cpp
TMovingAverageSampler<64> FrameCostSampler;
FrameCostSampler.AddSample(ElapsedMicroseconds);

const double AvgUs = FrameCostSampler.GetAverage();
const double PeakUs = FrameCostSampler.GetMax();
```

## 服务定位 `FGameServiceLocator`

头文件：`#include "Service/FGameServiceLocator.h"`、`#include "Service/FScopedServiceRegistration.h"`

```cpp
class GAMECORE_API FGameServiceLocator {
public:
    [[nodiscard]] static TSharedRef<FGameServiceLocator> GetShared(const UObject* WorldContextObject = nullptr);
    static FGameServiceLocator& Get(const UObject* WorldContextObject = nullptr);
    static void InitializeWorldCleanup();
    static void Shutdown();

    template <typename TInterface>
    void RegisterService(
        TSharedRef<TInterface, ESPMode::ThreadSafe> ServiceInstance,
        FName ServiceName = NAME_None
    );

    template <typename TInterface>
    [[nodiscard]] TSharedPtr<TInterface, ESPMode::ThreadSafe> Resolve(FName ServiceName = NAME_None) const;

    template <typename TInterface>
    [[nodiscard]] TSharedRef<TInterface, ESPMode::ThreadSafe> ResolveRequired(FName ServiceName = NAME_None) const;

    template <typename TInterface>
    [[nodiscard]] bool HasService(FName ServiceName = NAME_None) const;
    [[nodiscard]] bool HasService(FName ServiceName) const;

    template <typename TInterface>
    bool UnregisterService();
    template <typename TInterface>
    bool UnregisterServiceIfMatches(const TWeakPtr<void, ESPMode::ThreadSafe>& ExpectedInstance);
    bool UnregisterService(FName ServiceName);

    void Reset();
    [[nodiscard]] int32 Num() const;
    [[nodiscard]] bool IsEmpty() const;
    int32 GetNamedServiceNames(TArray<FName>& OutNames) const;
};
```

| 接口 | 参数 | 返回 / 行为 |
| :--- | :--- | :--- |
| `GetShared` / `Get` | 可选 `WorldContextObject` | 返回进程级全局根定位器或有效 `UWorld` 独立 PIE 定位器（销毁期回退全局） |
| `RegisterService<T>` | 线程安全 `TSharedRef<TInterface>`，可选 `ServiceName` | `NAME_None` 注册类型单例，否则注册具名服务；写锁内覆盖同键条目并记录 `LogGameCoreService` |
| `Resolve<T>` | 可选 `ServiceName` | 命中且类型指纹一致返回共享指针，否则在出锁后记录日志并返回 `nullptr` |
| `ResolveRequired<T>` | 可选 `ServiceName` | 解析失败触发 `checkf`，返回 `TSharedRef` |
| `HasService<T>(Name)` / `HasService(Name)` | 类型或名称 | 存在且类型指纹匹配（或具名服务存在）返回 `true` |
| `UnregisterService<T>` / `UnregisterServiceIfMatches<T>` / `UnregisterService(Name)` | 类型 / 期望实例弱引用 / 名称 | 成功移除返回 `true`；`FScopedServiceRegistration` 析构走实例匹配注销且提供 `explicit operator bool()` |
| `Reset` | 无 | 清空全部类型与具名服务并在锁外安全析构旧实例 |
| `Num` / `IsEmpty` | 无 | 服务总数 / 是否为空 |
| `GetNamedServiceNames` | 输出数组 | 返回具名服务数量 |

- **线程**：读写分离；注册、注销、`Reset` 持写锁（旧实例与日志均在锁外释放/输出），`Resolve`、`HasService` 持读锁。
- **生命周期**：持有 `TSharedPtr` 强引用，直到注销或 `Reset()`；`FScopedServiceRegistration` 支持按实例匹配防误删已被覆盖的新服务，并支持 `explicit operator bool()`。
- **类型安全**：具名服务额外校验 64 位类型指纹，不匹配返回 `nullptr` 并记录 `LogGameCoreService` 警告，不会执行错误强转。
- **使用约束**：`TInterface` 按抽象接口类型使用；具名服务为空名时按类型服务路径处理。

```cpp
struct ICombatCalculatorService {
    virtual ~ICombatCalculatorService() = default;
    virtual int32 CalculateDamage(int32 BaseAtk, int32 TargetDef) const = 0;
};

FGameServiceLocator::Get().RegisterService<ICombatCalculatorService>(
    MakeShared<FStandardCombatCalculator, ESPMode::ThreadSafe>()
);

if (TSharedPtr<ICombatCalculatorService> Calculator =
        FGameServiceLocator::Get().Resolve<ICombatCalculatorService>()) {
    const int32 FinalDamage = Calculator->CalculateDamage(100, 40);
}
```

## 模块关停 `FGameCoreModule`

实现位置：`Source/GameCore/Private/GameCore.cpp`

```cpp
void FGameCoreModule::ShutdownModule() {
    if (EndFrameScratchpadHandle.IsValid()) {
        FCoreDelegates::OnEndFrame.Remove(EndFrameScratchpadHandle);
        EndFrameScratchpadHandle.Reset();
    }

    FGameThreadTaskRunner::CancelAllPendingTasks();
    constexpr double ShutdownFlushTimeoutSeconds = 1.0;
    const bool bFlushedCleanly = FGameThreadTaskRunner::FlushInFlightTasks(ShutdownFlushTimeoutSeconds);
    FGameThreadTaskRunner::Shutdown();
    FScopedFrameScratchpad::ReleaseThreadLocalArena();
    FListenerHub::Shutdown();
    FGameServiceLocator::Shutdown();
    FConfigRegistry::Shutdown();
}
```

- **线程**：由引擎模块管理器在关停阶段调用，业务代码不应主动调用。
- **生命周期**：按严格 LIFO 逆序摘除 `OnEndFrame` 刮擦复位委托、取消尚未开始的后台任务、以 1.0 秒超时排空在飞任务并销毁 Runner 追踪表、释放线程局部帧刮擦池堆块，最后依次关闭事件总线、服务定位器与配置注册表，杜绝卸载后悬垂回调与堆块泄漏。
- **失败语义**：`FlushInFlightTasks(1.0)` 超时后不再无限等待，防止关停挂死。

## 常见错误与边界

- **类型指纹不匹配**：具名服务用错误接口 `Resolve` 返回 `nullptr`，不会抛出或强转；检查 `LogGameCoreService` 警告定位。
- **断言接口**：`ResolveRequired` 在未注册时触发 `checkf`，只用于系统关键依赖，可恢复路径请用 `Resolve`。
- **单例残留**：`FGameServiceLocator::Get()` 为进程级单例，测试或会话切换时需显式 `Reset()`。
- **Shipping 擦除**：`GAME_SCOPED_CPU_TIMER` 在 Shipping 下不产生计时对象，回调不会执行，勿在回调中承载业务副作用。
- **极值语义**：`TMovingAverageSampler::GetMin` / `GetMax` 是历史极值，窗口回绕不会淘汰旧极值。
- **锁开销**：`Num()` / `IsEmpty()` 也会获取读锁；每帧热路径可缓存结果，避免重复加锁。

## 相关文档

<details>
<summary>自动化测试用例与基准</summary>

- `Game.Core.Profiling.CpuTimer.Basic`
- `Game.Core.Profiling.CpuTimer.MovingAverageSampler`
- `Game.Core.Service.ServiceLocator.TypeAndNamed`
- `Game.Core.Service.ServiceLocator.Concurrency`（5000 次 `ParallelFor` 并发解析）
- `Game.Core.Perf.VersionedCacheFind`（200,000 次，预算 < 2000 ns/op，实测 ~10 ns/op，历史 Development 构建参考值）
- `Game.Core.Perf.ListenerHubThroughput`（100,000 次，预算 < 5000 ns/op，实测 ~17 ns/op，历史 Development 构建参考值）

```bash
python3 .scripts/run_automation_tests.py --case Game.Core.Profiling
python3 .scripts/run_automation_tests.py --case Game.Core.Service
python3 .scripts/run_automation_tests.py --case Game.Core.Perf
```

</details>

- [插件 README](../../README.md)
- [架构概览](../Architecture/Overview.md)
- [性能基准](../Architecture/Performance.md)
- [快速上手](../Guides/QuickStart.md)
