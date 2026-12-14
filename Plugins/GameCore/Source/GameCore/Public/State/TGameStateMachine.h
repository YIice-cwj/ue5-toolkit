/**
 * @file TGameStateMachine.h
 * @brief 强类型通用有限状态机模板（支持优先级守卫跃迁、链式重入拉平与驻留计时）
 */

#pragma once

#include "CoreMinimal.h"

#include <type_traits>

#include "Logging/GameCoreLog.h"

/**
 * @brief 状态枚举编译期约束概念
 * @tparam T 待校验的状态枚举类型
 */
template <typename T>
concept CGameStateEnum = std::is_enum_v<T>;

/**
 * @brief 强类型事件与守卫驱动有限状态机模板
 * @tparam TStateEnum 状态枚举类型
 */
template <CGameStateEnum TStateEnum>
class TGameStateMachine {
public:
    using StateType = TStateEnum;
    using FEnterCallback = TFunction<void(StateType PreviousState)>;
    using FUpdateCallback = TFunction<void(float DeltaSeconds)>;
    using FExitCallback = TFunction<void(StateType NextState)>;
    using FTransitionGuard = TFunction<bool()>;
    using FStateChangedObserver = TFunction<void(StateType PreviousState, StateType NewState)>;

    /**
     * @brief 单个状态的生命周期回调集合
     */
    struct FStateCallbacks {
        FEnterCallback OnEnter;
        FUpdateCallback OnUpdate;
        FExitCallback OnExit;
    };

private:
    struct FTransitionRule {
        StateType TargetState{};
        FTransitionGuard Guard;
        int32 Priority = 0;
    };

    /**
     * @brief RAII 退出回调栈深度守卫：维护 ExitCallbackDepth 与 bIsExitingState，跨世代重入或重启后离开回调栈仍准确归位
     */
    class FScopedExitFlagGuard {
    public:
        /**
         * @brief 进入退出回调保护作用域并递增退出深度
         * @param InOwner 所属状态机实例指针
         */
        explicit FScopedExitFlagGuard(TGameStateMachine* InOwner) noexcept
            : Owner(InOwner) {
            ++Owner->ExitCallbackDepth;
            Owner->bIsExitingState = true;
        }

        /**
         * @brief 析构时精确递减退出深度，并在完全离开退出回调栈时归位 bIsExitingState
         */
        ~FScopedExitFlagGuard() noexcept {
            --Owner->ExitCallbackDepth;
            Owner->bIsExitingState = (Owner->ExitCallbackDepth > 0);
        }

        FScopedExitFlagGuard(const FScopedExitFlagGuard&) = delete;
        FScopedExitFlagGuard& operator=(const FScopedExitFlagGuard&) = delete;

    private:
        TGameStateMachine* Owner;
    };

public:
    static constexpr int32 MaxChainedTransitions = 8;

public:
    TGameStateMachine() = default;
    ~TGameStateMachine() = default;

    TGameStateMachine(const TGameStateMachine&) = delete;
    TGameStateMachine& operator=(const TGameStateMachine&) = delete;

    /**
     * @brief 移动构造函数（源状态机处于非跃迁安全态，移交配置并重置源运行态）
     * @param Other 源状态机
     */
    TGameStateMachine(TGameStateMachine&& Other) noexcept
        : States(MoveTemp(Other.States))
        , Transitions(MoveTemp(Other.Transitions))
        , OnStateChanged(MoveTemp(Other.OnStateChanged))
        , QueuedStates(MoveTemp(Other.QueuedStates))
        , CurrentState(Other.CurrentState)
        , PreviousState(Other.PreviousState)
        , TransitionEpoch(Other.TransitionEpoch + 1ULL)
        , TimeInCurrentState(Other.TimeInCurrentState)
        , QueuedHeadIndex(Other.QueuedHeadIndex)
        , bIsRunning(Other.bIsRunning)
        , bChainTruncated(Other.bChainTruncated) {
        checkf(
            !Other.bIsTransitioning && !Other.bIsExitingState,
            TEXT("【状态机】禁止在状态机处于 OnEnter/OnExit 跃迁回调期间执行移动构造。")
        );
        Other.QueuedStates.Reset();
        Other.CurrentState = StateType{};
        Other.PreviousState = StateType{};
        ++Other.TransitionEpoch;
        Other.TimeInCurrentState = 0.0f;
        Other.QueuedHeadIndex = 0;
        Other.ExitCallbackDepth = 0;
        Other.bIsRunning = false;
        Other.bIsTransitioning = false;
        Other.bIsExitingState = false;
        Other.bChainTruncated = false;
    }

    /**
     * @brief 移动赋值运算符（源与目标均不得处于回调跃迁中）
     * @param Other 源状态机
     * @return 自身引用
     */
    TGameStateMachine& operator=(TGameStateMachine&& Other) noexcept {
        if (this != &Other) {
            checkf(
                !bIsTransitioning && !bIsExitingState && !Other.bIsTransitioning && !Other.bIsExitingState,
                TEXT("【状态机】禁止在状态机处于 OnEnter/OnExit 跃迁回调期间执行移动赋值。")
            );
            States = MoveTemp(Other.States);
            Transitions = MoveTemp(Other.Transitions);
            OnStateChanged = MoveTemp(Other.OnStateChanged);
            QueuedStates = MoveTemp(Other.QueuedStates);
            CurrentState = Other.CurrentState;
            PreviousState = Other.PreviousState;
            ++TransitionEpoch;
            TimeInCurrentState = Other.TimeInCurrentState;
            QueuedHeadIndex = Other.QueuedHeadIndex;
            ExitCallbackDepth = 0;
            bIsRunning = Other.bIsRunning;
            bIsTransitioning = false;
            bIsExitingState = false;
            bChainTruncated = Other.bChainTruncated;

            Other.QueuedStates.Reset();
            Other.CurrentState = StateType{};
            Other.PreviousState = StateType{};
            ++Other.TransitionEpoch;
            Other.TimeInCurrentState = 0.0f;
            Other.QueuedHeadIndex = 0;
            Other.ExitCallbackDepth = 0;
            Other.bIsRunning = false;
            Other.bIsTransitioning = false;
            Other.bIsExitingState = false;
            Other.bChainTruncated = false;
        }
        return *this;
    }

    /**
     * @brief 注册或覆盖指定状态的生命周期回调集合
     * @param State 目标状态枚举值
     * @param Callbacks 进入、更新与退出回调
     */
    void RegisterState(StateType State, FStateCallbacks Callbacks);

    /**
     * @brief 为源状态添加一条带优先级的条件守卫自动转换规则（高优先级规则优先求值；空 Guard 或自转移规则将被忽略）
     * @param FromState 源状态
     * @param ToState 目标状态
     * @param Guard 返回 true 时触发跃迁的守卫谓词
     * @param Priority 规则求值优先级（数值越大越先检查，默认 0）
     */
    void AddTransition(StateType FromState, StateType ToState, FTransitionGuard Guard, int32 Priority = 0);

    /**
     * @brief 以指定初始状态启动状态机并触发初始态 OnEnter（若已处于运行态则先执行 Stop；若 OnExit 期间已重入重启则外层退避避免覆盖）
     * @param InitialState 初始状态枚举值
     */
    void Start(StateType InitialState);

    /**
     * @brief 停止状态机运行并触发当前状态 OnExit（停止态下传入当前状态自身表示终止退出）
     */
    void Stop();

    /**
     * @brief 推进单帧逻辑：先基于规则快照按优先级求值守卫，再按需累加正向 DeltaSeconds 并执行活跃状态 OnUpdate
     * @param DeltaSeconds 帧流逝时间（秒）
     */
    void Update(float DeltaSeconds);

    /**
     * @brief 显式请求切换至目标状态（非跃迁期同状态切换忽略；跃迁回调重入期统一追加至 FIFO 队列并在主循环末尾拉平去重）
     * @param NewState 目标新状态
     * @return 成功触发或入队状态跃迁返回 true
     */
    bool ChangeState(StateType NewState);

    /**
     * @brief 检查指定状态是否已显式注册回调节点
     * @param State 待查询状态枚举值
     * @return 已注册返回 true
     */
    [[nodiscard]] bool HasState(StateType State) const noexcept {
        return States.Contains(State);
    }

    /**
     * @brief 获取已注册状态节点总数
     * @return 状态节点总数
     */
    [[nodiscard]] int32 GetStateCount() const noexcept {
        return States.Num();
    }

    /**
     * @brief 获取所有已注册的状态枚举列表
     * @param OutStates 接收状态列表的输出数组
     * @return 状态节点数量
     */
    int32 GetRegisteredStates(TArray<StateType>& OutStates) const {
        States.GenerateKeyArray(OutStates);
        return OutStates.Num();
    }

    /**
     * @brief 查询指定状态配置的自动转换规则数量
     * @param State 目标源状态
     * @return 规则数量
     */
    [[nodiscard]] int32 GetTransitionCount(StateType State) const noexcept {
        if (const TSharedRef<TArray<FTransitionRule>>* Rules = Transitions.Find(State)) {
            return (*Rules)->Num();
        }
        return 0;
    }

    /**
     * @brief 清除指定源状态的所有自动转换规则
     * @param State 目标源状态
     */
    void ClearTransitions(StateType State) {
        Transitions.Remove(State);
    }

    /**
     * @brief 设置全局状态跃迁完成监听回调
     * @param InObserver 监听闭包
     */
    void SetOnStateChanged(FStateChangedObserver InObserver);

    /**
     * @brief 清空所有状态定义、转换规则与运行态
     * @param bFireExitIfRunning 若当前处于运行态，是否在清表前先调用 Stop 触发当前态 OnExit
     */
    void Reset(bool bFireExitIfRunning = false);

    /**
     * @brief 获取当前所处状态
     * @return 当前状态枚举值
     */
    [[nodiscard]] StateType GetCurrentState() const noexcept {
        return CurrentState;
    }

    /**
     * @brief 获取上一次所处状态
     * @return 前一状态枚举值
     */
    [[nodiscard]] StateType GetPreviousState() const noexcept {
        return PreviousState;
    }

    /**
     * @brief 获取在当前状态已累计驻留的秒数
     * @return 驻留时长（秒）
     */
    [[nodiscard]] float GetTimeInCurrentState() const noexcept {
        return TimeInCurrentState;
    }

    /**
     * @brief 检查状态机是否正在运行中
     * @return 已启动未停止返回 true
     */
    [[nodiscard]] bool IsRunning() const noexcept {
        return bIsRunning;
    }

    /**
     * @brief 查询最近一次状态跃迁是否因达到 MaxChainedTransitions 上限而被截断熔断
     * @return 发生链式熔断返回 true
     */
    [[nodiscard]] bool WasTransitionChainTruncated() const noexcept {
        return bChainTruncated;
    }

private:
    /**
     * @brief 按状态枚举查找并钉住对应回调集合共享指针
     * @param State 目标状态枚举值
     * @return 若状态已注册回调则返回共享指针，否则返回空指针
     */
    [[nodiscard]] TSharedPtr<const FStateCallbacks> FindStateCallbacks(StateType State) const noexcept {
        if (const TSharedRef<const FStateCallbacks>* NodePtr = States.Find(State)) {
            return *NodePtr;
        }
        return nullptr;
    }

    /**
     * @brief 在不发生内存搬移的前提下以 O(1) 游标弹出队列头部待切换状态
     * @param OutState 传出队头目标状态
     * @return 弹出成功返回 true，队列为空返回 false
     */
    bool PopQueuedState(StateType& OutState) {
        if (QueuedHeadIndex < QueuedStates.Num()) {
            OutState = QueuedStates[QueuedHeadIndex++];
            if (QueuedHeadIndex >= QueuedStates.Num()) {
                QueuedStates.Reset();
                QueuedHeadIndex = 0;
            }
            return true;
        }
        return false;
    }

    /**
     * @brief 清空内部跃迁队列并重置队头游标
     */
    void ResetQueue() {
        QueuedStates.Reset();
        QueuedHeadIndex = 0;
    }

    /**
     * @brief 获取队列中尚未消费的待切换状态数量
     * @return 队列深度
     */
    [[nodiscard]] int32 GetQueuedCount() const noexcept {
        return QueuedStates.Num() - QueuedHeadIndex;
    }

    /**
     * @brief 针对当前驻留状态按优先级求值守卫规则并在命中时触发跃迁
     * @param EvaluatedState 进入 Update 时锁定的评估状态
     * @param EntryEpoch 进入 Update 时锁定的跃迁世代
     * @return 评估期间未发生停机或跨世代重置返回 true，否则返回 false
     */
    bool EvaluateTransitionsForState(StateType EvaluatedState, uint64 EntryEpoch);

    /**
     * @brief 执行单步状态切换（OnExit -> 更新状态 -> OnEnter -> OnStateChanged）
     * @param PendingTarget 本步切换目标状态
     * @param ActiveEpoch 当前活跃跃迁世代
     * @return 执行后状态机仍运行且世代未变更返回 true，否则返回 false
     */
    bool ExecuteSingleTransitionStep(StateType PendingTarget, uint64 ActiveEpoch);

    /**
     * @brief 执行主状态跃迁循环并拉平消费回调重入产生的 FIFO 切态队列
     * @param InitialTarget 初始目标状态
     */
    void ExecuteTransitionLoop(StateType InitialTarget);

private:
    TMap<StateType, TSharedRef<const FStateCallbacks>> States;
    TMap<StateType, TSharedRef<TArray<FTransitionRule>>> Transitions;
    TSharedPtr<const FStateChangedObserver> OnStateChanged;
    TArray<StateType, TInlineAllocator<MaxChainedTransitions>> QueuedStates;
    StateType CurrentState{};
    StateType PreviousState{};
    uint64 TransitionEpoch = 0ULL;
    float TimeInCurrentState = 0.0f;
    int32 QueuedHeadIndex = 0;
    int32 ExitCallbackDepth = 0;
    bool bIsRunning = false;
    bool bIsTransitioning = false;
    bool bIsExitingState = false;
    bool bChainTruncated = false;
};

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::RegisterState(StateType State, FStateCallbacks Callbacks) {
    States.Add(State, MakeShared<FStateCallbacks>(MoveTemp(Callbacks)));
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::AddTransition(
    StateType FromState,
    StateType ToState,
    FTransitionGuard Guard,
    int32 Priority
) {
    if (!Guard || FromState == ToState) {
        GAMECORE_LOG(
            LogGameCoreState,
            Verbose,
            TEXT("【状态机】忽略无效转换规则（空 Guard 或同态自转移：From=%lld，To=%lld）。"),
            static_cast<int64>(FromState),
            static_cast<int64>(ToState)
        );
        return;
    }
    TSharedRef<TArray<FTransitionRule>>* ExistingPtr = Transitions.Find(FromState);
    if (ExistingPtr == nullptr) {
        TSharedRef<TArray<FTransitionRule>> Created = MakeShared<TArray<FTransitionRule>>();
        Created->Add(FTransitionRule{ToState, MoveTemp(Guard), Priority});
        Transitions.Add(FromState, MoveTemp(Created));
        return;
    }

    if (!ExistingPtr->IsUnique()) {
        *ExistingPtr = MakeShared<TArray<FTransitionRule>>(**ExistingPtr);
    }
    TArray<FTransitionRule>& RuleList = **ExistingPtr;
    int32 InsertIndex = RuleList.Num();
    for (int32 Index = 0; Index < RuleList.Num(); ++Index) {
        if (Priority > RuleList[Index].Priority) {
            InsertIndex = Index;
            break;
        }
    }
    RuleList.Insert(FTransitionRule{ToState, MoveTemp(Guard), Priority}, InsertIndex);
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::Start(StateType InitialState) {
    if (bIsRunning) {
        const uint64 ExpectedStopEpoch = TransitionEpoch + 1ULL;
        Stop();
        if (bIsRunning || TransitionEpoch != ExpectedStopEpoch) {
            return;
        }
    }

    const uint64 ActiveEpoch = ++TransitionEpoch;
    ResetQueue();
    bChainTruncated = false;
    PreviousState = InitialState;
    CurrentState = InitialState;
    TimeInCurrentState = 0.0f;
    bIsRunning = true;
    GAMECORE_LOG(LogGameCoreState, Verbose, TEXT("【状态机】启动状态机：初始状态=%lld，世代=%llu。"), static_cast<int64>(InitialState), ActiveEpoch);

    bIsTransitioning = true;
    const TSharedPtr<const FStateCallbacks> StateCallbacksPin = FindStateCallbacks(CurrentState);
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnEnter) {
        StateCallbacksPin->OnEnter(PreviousState);
    }
    if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
        return;
    }
    bIsTransitioning = false;

    StateType NextTarget{};
    while (bIsRunning && TransitionEpoch == ActiveEpoch && PopQueuedState(NextTarget)) {
        if (NextTarget != CurrentState) {
            ExecuteTransitionLoop(NextTarget);
            break;
        }
    }
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::Stop() {
    if (!bIsRunning) {
        return;
    }
    ++TransitionEpoch;
    ResetQueue();
    bIsRunning = false;
    bIsTransitioning = false;
    GAMECORE_LOG(LogGameCoreState, Verbose, TEXT("【状态机】停止状态机：退出状态=%lld，世代=%llu。"), static_cast<int64>(CurrentState), TransitionEpoch);

    if (bIsExitingState) {
        return;
    }

    const TSharedPtr<const FStateCallbacks> StateCallbacksPin = FindStateCallbacks(CurrentState);
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnExit) {
        const FScopedExitFlagGuard ExitGuard(this);
        StateCallbacksPin->OnExit(CurrentState);
    }
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::Update(float DeltaSeconds) {
    if (!bIsRunning) {
        return;
    }

    const uint64 EntryEpoch = TransitionEpoch;
    const StateType EvaluatedState = CurrentState;
    if (!EvaluateTransitionsForState(EvaluatedState, EntryEpoch)) {
        return;
    }

    if (DeltaSeconds > 0.0f) {
        TimeInCurrentState += DeltaSeconds;
    }

    const TSharedPtr<const FStateCallbacks> StateCallbacksPin = FindStateCallbacks(CurrentState);
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnUpdate) {
        StateCallbacksPin->OnUpdate(DeltaSeconds);
    }
}

template <CGameStateEnum TStateEnum>
bool TGameStateMachine<TStateEnum>::ChangeState(StateType NewState) {
    if (!bIsRunning) {
        GAMECORE_LOG(
            LogGameCoreState,
            Verbose,
            TEXT("【状态机】状态机未运行，忽略 ChangeState 请求（目标=%lld）。"),
            static_cast<int64>(NewState)
        );
        return false;
    }
    if (bIsTransitioning) {
        if (GetQueuedCount() < MaxChainedTransitions) {
            QueuedStates.Add(NewState);
            return true;
        }
        bChainTruncated = true;
        GAMECORE_LOG(
            LogGameCoreState,
            Warning,
            TEXT("【状态机】状态跃迁队列已达上限 MaxChainedTransitions (%d)，后续排队跃迁已被截断。"),
            MaxChainedTransitions
        );
        return false;
    }
    if (CurrentState == NewState) {
        return false;
    }

    bChainTruncated = false;
    ExecuteTransitionLoop(NewState);
    return true;
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::SetOnStateChanged(FStateChangedObserver InObserver) {
    if (InObserver) {
        OnStateChanged = MakeShared<const FStateChangedObserver>(MoveTemp(InObserver));
    } else {
        OnStateChanged.Reset();
    }
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::Reset(bool bFireExitIfRunning) {
    if (bFireExitIfRunning && bIsRunning) {
        Stop();
    }
    ++TransitionEpoch;
    States.Empty();
    Transitions.Empty();
    OnStateChanged.Reset();
    ResetQueue();
    CurrentState = StateType{};
    PreviousState = StateType{};
    TimeInCurrentState = 0.0f;
    bIsRunning = false;
    bIsTransitioning = false;
    bIsExitingState = (ExitCallbackDepth > 0);
    bChainTruncated = false;
}

template <CGameStateEnum TStateEnum>
bool TGameStateMachine<TStateEnum>::EvaluateTransitionsForState(StateType EvaluatedState, uint64 EntryEpoch) {
    const TSharedRef<TArray<FTransitionRule>>* RulesPtr = Transitions.Find(EvaluatedState);
    if (RulesPtr == nullptr) {
        return true;
    }

    const TSharedRef<const TArray<FTransitionRule>> RulesSnapshot = *RulesPtr;
    for (const FTransitionRule& Rule : *RulesSnapshot) {
        const bool bTriggered = Rule.Guard();
        if (!bIsRunning || TransitionEpoch != EntryEpoch) {
            return false;
        }
        if (CurrentState != EvaluatedState) {
            break;
        }
        if (bTriggered) {
            ChangeState(Rule.TargetState);
            break;
        }
    }
    return bIsRunning && TransitionEpoch == EntryEpoch;
}

template <CGameStateEnum TStateEnum>
bool TGameStateMachine<TStateEnum>::ExecuteSingleTransitionStep(StateType PendingTarget, uint64 ActiveEpoch) {
    const StateType DepartingState = CurrentState;
    const TSharedPtr<const FStateCallbacks> ExitCallbacksPin = FindStateCallbacks(DepartingState);
    if (ExitCallbacksPin.IsValid() && ExitCallbacksPin->OnExit) {
        const FScopedExitFlagGuard ExitGuard(this);
        ExitCallbacksPin->OnExit(PendingTarget);
    }

    if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
        return false;
    }

    PreviousState = DepartingState;
    CurrentState = PendingTarget;
    TimeInCurrentState = 0.0f;

    const TSharedPtr<const FStateCallbacks> EnterCallbacksPin = FindStateCallbacks(CurrentState);
    if (EnterCallbacksPin.IsValid() && EnterCallbacksPin->OnEnter) {
        EnterCallbacksPin->OnEnter(PreviousState);
    }

    if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
        return false;
    }

    if (const TSharedPtr<const FStateChangedObserver> ObserverPin = OnStateChanged) {
        (*ObserverPin)(PreviousState, CurrentState);
    }

    return bIsRunning && TransitionEpoch == ActiveEpoch;
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::ExecuteTransitionLoop(StateType InitialTarget) {
    const uint64 ActiveEpoch = TransitionEpoch;
    bIsTransitioning = true;
    StateType PendingTarget = InitialTarget;
    int32 ExecutedSteps = 0;

    for (;;) {
        if (!ExecuteSingleTransitionStep(PendingTarget, ActiveEpoch)) {
            return;
        }
        ++ExecutedSteps;

        bool bHasNextTarget = false;
        StateType Candidate{};
        while (PopQueuedState(Candidate)) {
            if (Candidate != CurrentState) {
                PendingTarget = Candidate;
                bHasNextTarget = true;
                break;
            }
        }
        if (!bHasNextTarget) {
            break;
        }
        if (ExecutedSteps >= MaxChainedTransitions) {
            bChainTruncated = true;
            GAMECORE_LOG(
                LogGameCoreState,
                Warning,
                TEXT("【状态机】链式跃迁步数已达上限 MaxChainedTransitions (%d)，已熔断终止后续链式跃迁。"),
                MaxChainedTransitions
            );
            break;
        }
    }

    ResetQueue();
    bIsTransitioning = false;
}
