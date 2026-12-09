/**
 * @file TGameStateMachine.h
 * @brief 强类型通用有限状态机模板（支持优先级守卫跃迁、链式重入拉平与驻留计时）
 */

#pragma once

#include "CoreMinimal.h"
#include "Logging/GameCoreLog.h"

#include <type_traits>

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

public:
    static constexpr int32 MaxChainedTransitions = 8;

public:
    TGameStateMachine() = default;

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
            TEXT("【State】禁止在状态机处于 OnEnter/OnExit 跃迁回调期间执行移动构造。")
        );
        Other.QueuedStates.Reset();
        Other.CurrentState = StateType{};
        Other.PreviousState = StateType{};
        ++Other.TransitionEpoch;
        Other.TimeInCurrentState = 0.0f;
        Other.QueuedHeadIndex = 0;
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
                TEXT("【State】禁止在状态机处于 OnEnter/OnExit 跃迁回调期间执行移动赋值。")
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
     * @brief 以指定初始状态启动状态机并触发初始态 OnEnter（若已处于运行态则先执行 Stop 触发旧态 OnExit；回调内请求切态按 FIFO 队列拉平执行）
     * @param InitialState 初始状态枚举值
     */
    void Start(StateType InitialState);

    /**
     * @brief 停止状态机运行并触发当前状态 OnExit（停止态下传入当前状态自身表示终止退出）
     */
    void Stop();

    /**
     * @brief 推进单帧逻辑：先基于规则快照按优先级求值守卫，再执行活跃状态 OnUpdate 并累加驻留时长
     * @param DeltaSeconds 帧流逝时间（秒）
     */
    void Update(float DeltaSeconds);

    /**
     * @brief 显式请求切换至目标状态（允许跃迁至未绑定回调的轻量纯枚举标签状态；若需强制校验已注册回调请配合 HasState 使用；若处于回调重入中则入 FIFO 队列拉平顺序执行，同状态切换直接忽略）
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
        if (const TSharedPtr<TArray<FTransitionRule>>* Rules = Transitions.Find(State)) {
            return Rules->IsValid() ? (*Rules)->Num() : 0;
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
        return FMath::Max(0, QueuedStates.Num() - QueuedHeadIndex);
    }

    /**
     * @brief 针对当前驻留状态按优先级求值守卫规则并在命中时触发跃迁
     * @param EvaluatedState 进入 Update 时锁定的评估状态
     * @param EntryEpoch 进入 Update 时锁定的跃迁世代
     * @return 评估期间未发生停机或跨世代重置返回 true，否则返回 false
     */
    bool EvaluateTransitionsForState(StateType EvaluatedState, uint64 EntryEpoch);

    /**
     * @brief 执行主状态跃迁循环并拉平消费回调重入产生的 FIFO 切态队列
     * @param InitialTarget 初始目标状态
     */
    void ExecuteTransitionLoop(StateType InitialTarget);

private:
    TMap<StateType, TSharedPtr<const FStateCallbacks>> States;
    TMap<StateType, TSharedPtr<TArray<FTransitionRule>>> Transitions;
    FStateChangedObserver OnStateChanged;
    TArray<StateType, TInlineAllocator<MaxChainedTransitions>> QueuedStates;
    StateType CurrentState{};
    StateType PreviousState{};
    uint64 TransitionEpoch = 0ULL;
    float TimeInCurrentState = 0.0f;
    int32 QueuedHeadIndex = 0;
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
        return;
    }
    TSharedPtr<TArray<FTransitionRule>>& RuleListPtr = Transitions.FindOrAdd(FromState);
    if (!RuleListPtr.IsValid()) {
        RuleListPtr = MakeShared<TArray<FTransitionRule>>();
    } else if (!RuleListPtr.IsUnique()) {
        RuleListPtr = MakeShared<TArray<FTransitionRule>>(*RuleListPtr);
    }

    TArray<FTransitionRule>& RuleList = *RuleListPtr;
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
        Stop();
    }

    const uint64 ActiveEpoch = ++TransitionEpoch;
    ResetQueue();
    bChainTruncated = false;
    PreviousState = InitialState;
    CurrentState = InitialState;
    TimeInCurrentState = 0.0f;
    bIsRunning = true;

    bIsTransitioning = true;
    TSharedPtr<const FStateCallbacks> StateCallbacksPin;
    if (const TSharedPtr<const FStateCallbacks>* NodePtr = States.Find(CurrentState)) {
        StateCallbacksPin = *NodePtr;
    }
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnEnter) {
        StateCallbacksPin->OnEnter(PreviousState);
    }
    if (TransitionEpoch != ActiveEpoch) {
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
    const uint64 StopEpoch = ++TransitionEpoch;
    ResetQueue();
    bIsRunning = false;
    bIsTransitioning = false;

    if (bIsExitingState) {
        return;
    }

    TSharedPtr<const FStateCallbacks> StateCallbacksPin;
    if (const TSharedPtr<const FStateCallbacks>* NodePtr = States.Find(CurrentState)) {
        StateCallbacksPin = *NodePtr;
    }
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnExit) {
        bIsExitingState = true;
        StateCallbacksPin->OnExit(CurrentState);
        if (TransitionEpoch == StopEpoch) {
            bIsExitingState = false;
        }
    }
}

template <CGameStateEnum TStateEnum>
bool TGameStateMachine<TStateEnum>::EvaluateTransitionsForState(StateType EvaluatedState, uint64 EntryEpoch) {
    const TSharedPtr<TArray<FTransitionRule>>* RulesPtr = Transitions.Find(EvaluatedState);
    if (RulesPtr == nullptr || !RulesPtr->IsValid()) {
        return true;
    }

    const TSharedPtr<const TArray<FTransitionRule>> RulesSnapshot = *RulesPtr;
    for (const FTransitionRule& Rule : *RulesSnapshot) {
        if (!bIsRunning || TransitionEpoch != EntryEpoch || CurrentState != EvaluatedState) {
            return false;
        }
        if (Rule.TargetState != EvaluatedState && Rule.Guard && Rule.Guard()) {
            if (!bIsRunning || TransitionEpoch != EntryEpoch) {
                return false;
            }
            if (CurrentState == EvaluatedState) {
                ChangeState(Rule.TargetState);
            }
            break;
        }
    }
    return bIsRunning && TransitionEpoch == EntryEpoch;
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

    TSharedPtr<const FStateCallbacks> StateCallbacksPin;
    if (const TSharedPtr<const FStateCallbacks>* NodePtr = States.Find(CurrentState)) {
        StateCallbacksPin = *NodePtr;
    }
    if (StateCallbacksPin.IsValid() && StateCallbacksPin->OnUpdate) {
        StateCallbacksPin->OnUpdate(DeltaSeconds);
    }
}

template <CGameStateEnum TStateEnum>
bool TGameStateMachine<TStateEnum>::ChangeState(StateType NewState) {
    if (!bIsRunning) {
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
            TEXT("【State】状态跃迁队列已达上限 MaxChainedTransitions (%d)，后续排队跃迁已被截断。"),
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
    OnStateChanged = MoveTemp(InObserver);
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::Reset(bool bFireExitIfRunning) {
    if (bFireExitIfRunning && bIsRunning) {
        Stop();
    }
    ++TransitionEpoch;
    States.Empty();
    Transitions.Empty();
    OnStateChanged = nullptr;
    ResetQueue();
    CurrentState = StateType{};
    PreviousState = StateType{};
    TimeInCurrentState = 0.0f;
    bIsRunning = false;
    bIsTransitioning = false;
    bIsExitingState = false;
    bChainTruncated = false;
}

template <CGameStateEnum TStateEnum>
void TGameStateMachine<TStateEnum>::ExecuteTransitionLoop(StateType InitialTarget) {
    const uint64 ActiveEpoch = TransitionEpoch;
    bIsTransitioning = true;
    StateType PendingTarget = InitialTarget;

    for (int32 ChainStep = 0; ChainStep < MaxChainedTransitions && bIsRunning && TransitionEpoch == ActiveEpoch; ++ChainStep) {
        if (PendingTarget == CurrentState) {
            if (!PopQueuedState(PendingTarget)) {
                break;
            }
            continue;
        }

        const StateType DepartingState = CurrentState;
        TSharedPtr<const FStateCallbacks> ExitCallbacksPin;
        if (const TSharedPtr<const FStateCallbacks>* OldNodePtr = States.Find(DepartingState)) {
            ExitCallbacksPin = *OldNodePtr;
        }
        if (ExitCallbacksPin.IsValid() && ExitCallbacksPin->OnExit) {
            bIsExitingState = true;
            ExitCallbacksPin->OnExit(PendingTarget);
            if (TransitionEpoch == ActiveEpoch) {
                bIsExitingState = false;
            }
        }

        if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
            return;
        }

        PreviousState = DepartingState;
        CurrentState = PendingTarget;
        TimeInCurrentState = 0.0f;

        TSharedPtr<const FStateCallbacks> EnterCallbacksPin;
        if (const TSharedPtr<const FStateCallbacks>* NewNodePtr = States.Find(CurrentState)) {
            EnterCallbacksPin = *NewNodePtr;
        }
        if (EnterCallbacksPin.IsValid() && EnterCallbacksPin->OnEnter) {
            EnterCallbacksPin->OnEnter(PreviousState);
        }

        if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
            return;
        }

        if (OnStateChanged) {
            FStateChangedObserver ObserverCopy = OnStateChanged;
            ObserverCopy(PreviousState, CurrentState);
        }

        if (!bIsRunning || TransitionEpoch != ActiveEpoch) {
            return;
        }

        if (GetQueuedCount() <= 0) {
            break;
        }
        if (ChainStep + 1 >= MaxChainedTransitions) {
            bChainTruncated = true;
            GAMECORE_LOG(
                LogGameCoreState,
                Warning,
                TEXT("【State】链式跃迁步数已达上限 MaxChainedTransitions (%d)，已熔断终止后续链式跃迁。"),
                MaxChainedTransitions
            );
            break;
        }
        if (!PopQueuedState(PendingTarget)) {
            break;
        }
    }

    if (TransitionEpoch == ActiveEpoch) {
        ResetQueue();
        bIsTransitioning = false;
    }
}
