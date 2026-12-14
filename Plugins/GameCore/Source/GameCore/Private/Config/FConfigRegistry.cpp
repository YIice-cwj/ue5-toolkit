/**
 * @file FConfigRegistry.cpp
 * @brief FConfigRegistry 非模板实现（模板实现见 FConfigRegistry.h）
 */

#include "Config/FConfigRegistry.h"

#include <atomic>

#include "Config/FConfigPolicy.h"
#include "Core/TWorldScopedRegistry.h"
#include "Listener/FObserverStateBase.h"
#include "Listener/TCowListenerList.h"
#include "Logging/GameCoreLog.h"

/**
 * @brief 单键订阅状态：复用 TCowListenerList 管理条目的原子活跃守卫与锁外析构，通知统一在锁内入队实例派发器
 */
class FConfigRegistry::FWatcherState : public FObserverStateBase {
public:
    using FCallback = TFunction<void(const FConfigVariant&)>;

    /**
     * @brief 订阅条目结构（唯一 ID + 原子活跃守卫 + 类型擦除回调）
     */
    struct FWatcherEntry {
        /**
         * @brief 构造订阅条目
         * @param InCallback 类型擦除回调
         */
        explicit FWatcherEntry(FCallback InCallback)
            : Callback(MoveTemp(InCallback)) {
        }

        /**
         * @brief 移动构造函数
         * @param Other 源订阅条目
         */
        FWatcherEntry(FWatcherEntry&& Other) noexcept
            : SubscriptionId(Other.SubscriptionId)
            , bActive(Other.bActive.load(std::memory_order_relaxed))
            , Callback(MoveTemp(Other.Callback)) {
        }

        uint64 SubscriptionId = 0;
        std::atomic<bool> bActive{true};
        FCallback Callback;
    };

    FWatcherState() = default;

    /**
     * @brief 追加监听并返回唯一订阅 ID
     * @param InListener 类型擦除回调
     * @return 订阅 ID
     */
    [[nodiscard]] uint64 AddListener(FCallback InListener) {
        return Entries.Add(FWatcherEntry(MoveTemp(InListener)));
    }

    /**
     * @brief 抓取 COW 快照并移动变体追加至实例 FIFO 调度器（由调用方释放锁后统一排空）
     * @param InValue 本次提交的值变体右值
     * @param InDispatcher 所属配置注册表的 FIFO 派发器
     * @return 当前线程当选为 Drainer 返回 true
     */
    [[nodiscard]] bool Enqueue(FConfigVariant&& InValue, FNotificationDispatcher& InDispatcher) const {
        const typename TCowListenerList<FWatcherEntry>::FSnapshotPtr Snapshot = Entries.GetSnapshot();
        if (!Snapshot.IsValid()) {
            return false;
        }
        return InDispatcher.Enqueue(
            [Snapshot, BroadcastValue = MoveTemp(InValue)]() {
                for (const TSharedRef<FWatcherEntry, ESPMode::ThreadSafe>& Entry : *Snapshot) {
                    if (Entry->bActive.load(std::memory_order_acquire)) {
                        Entry->Callback(BroadcastValue);
                    }
                }
            }
        );
    }

    /**
     * @brief 按订阅 ID 移除监听
     * @param SubscriptionId 订阅 ID
     */
    void RemoveListener(uint64 SubscriptionId) override {
        Entries.Remove(SubscriptionId);
    }

    /**
     * @brief 检查是否已无活跃监听者
     * @return 为空返回 true
     */
    [[nodiscard]] bool IsEmpty() const {
        return Entries.Num() == 0;
    }

    /**
     * @brief 清空全部订阅条目
     */
    void ResetAll() {
        Entries.Reset();
    }

private:
    TCowListenerList<FWatcherEntry> Entries;
};

/**
 * @brief FConfigRegistry 专用 PIE 世界隔离策略适配器
 */
struct FConfigRegistry::FWorldTraits {
    /**
     * @brief 新建 PIE 世界配置表时从全局根配置表继承只读开关与默认配置
     * @param NewInstance 新建的世界配置表
     * @param GlobalInstance 全局根配置表
     */
    static void OnWorldInstanceCreated(FConfigRegistry& NewInstance, const FConfigRegistry& GlobalInstance) {
        NewInstance.InheritFrom(GlobalInstance);
    }

    /**
     * @brief 回收世界配置表时保留给外部持有的 TSharedRef 自然析构，仅释放映射所有权
     * @param RetiredInstance 待回收世界配置表
     */
    static void OnWorldInstanceRetired([[maybe_unused]] FConfigRegistry& RetiredInstance) {
    }

    /**
     * @brief 模块关停时清空全局根配置表
     * @param GlobalInstance 全局根配置表
     */
    static void OnGlobalShutdown(FConfigRegistry& GlobalInstance) {
        GlobalInstance.ResetAll();
    }

    /**
     * @brief 记录 PIE 配置表创建日志
     * @param WorldName 世界名称
     */
    static void LogWorldCreated(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】为世界 [%s] 创建独立 PIE 配置注册表。"), *WorldName);
    }

    /**
     * @brief 记录 PIE 配置表销毁回收日志
     * @param WorldName 世界名称
     */
    static void LogWorldDestroyed(const FString& WorldName) {
        GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】世界 [%s] 销毁，自动回收对应 PIE 隔离配置表。"), *WorldName);
    }

    /**
     * @brief 记录上下文不可用时回退至全局根配置表的追踪日志
     * @param WorldContextObject 调用方传入的上下文指针
     */
    static void LogWorldFallback(const UObject* WorldContextObject) {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Verbose,
            TEXT("【配置注册表】上下文对象 [%s] 未关联活跃世界或世界正在销毁，回退至全局根配置表。"),
            *GetNameSafe(WorldContextObject)
        );
    }

    /**
     * @brief 记录模块关停清理数量日志
     * @param WorldCount 本次释放的世界隔离实例数量
     */
    static void LogShutdown(int32 WorldCount) {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Verbose,
            TEXT("【配置注册表】模块卸载清理完成：释放世界注册表 %d 个。"),
            WorldCount
        );
    }

    /**
     * @brief 获取进程级 PIE 世界配置表管理器单例
     * @return 管理器引用
     */
    static Game::Core::Private::TWorldScopedRegistry<FConfigRegistry, FConfigRegistry::FWorldTraits>& Get() {
        static Game::Core::Private::TWorldScopedRegistry<FConfigRegistry, FConfigRegistry::FWorldTraits> Manager;
        return Manager;
    }
};

/**
 * @brief 析构函数：清空并失活所有残留订阅状态
 */
FConfigRegistry::~FConfigRegistry() {
    ResetAll();
}

/**
 * @brief 获取已注册配置项总数
 * @return 配置项数量
 */
int32 FConfigRegistry::Num() const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.Num();
}

/**
 * @brief 查询注册表是否为空
 * @return 无注册项返回 true
 */
bool FConfigRegistry::IsEmpty() const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.IsEmpty();
}

/**
 * @brief 获取所有已注册配置键名列表
 * @return 全部已注册键名数组
 */
TArray<FName> FConfigRegistry::GetRegisteredKeys() const {
    TArray<FName> Keys;
    FReadScopeLock ReadLock(RwLock);
    Entries.GenerateKeyArray(Keys);
    return Keys;
}

/**
 * @brief 查询配置键是否已注册
 * @param Name 配置键
 * @return 已注册返回 true
 */
bool FConfigRegistry::IsRegistered(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    return Entries.Contains(Name);
}

/**
 * @brief 查询指定配置键在当前构建配置下是否属于只读保护键
 * @param Name 配置键
 * @return 属于只读键返回 true
 */
bool FConfigRegistry::IsReadOnly(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    if (const FEntry* Entry = Entries.Find(Name)) {
        return Entry->bReadOnly;
    }
    return FConfigPolicy::IsBuiltinReadOnlyKey(Name);
}

/**
 * @brief 按类型擦除变体获取已注册配置值快照（未注册时返回空可选值）
 * @param Name 配置键
 * @return 变体可选对象
 */
TOptional<FConfigRegistry::FConfigVariant> FConfigRegistry::GetRawConfigOptional(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    if (const FEntry* Entry = Entries.Find(Name)) {
        return TOptional<FConfigVariant>(Entry->Value);
    }
    return TOptional<FConfigVariant>();
}

/**
 * @brief 获取全局版本号（每次注册/覆盖/新增继承自增）
 * @return 当前版本号
 */
uint32 FConfigRegistry::GetVersion() const noexcept {
    FReadScopeLock ReadLock(RwLock);
    return GlobalVersion;
}

/**
 * @brief 从另一个配置注册表增量继承缺失条目（保留本表已有覆盖值，保持版本号单调递增并通知新增键订阅者）
 * @param Other 源注册表引用
 */
void FConfigRegistry::InheritFrom(const FConfigRegistry& Other) {
    if (this == &Other) {
        return;
    }

    TMap<FName, FEntry> CopiedEntries;
    {
        FReadScopeLock OtherReadLock(Other.RwLock);
        CopiedEntries = Other.Entries;
    }

    bool bShouldDrain = false;
    int32 AddedCount = 0;
    {
        FWriteScopeLock WriteLock(RwLock);
        for (const TPair<FName, FEntry>& Pair : CopiedEntries) {
            if (Entries.Contains(Pair.Key)) {
                continue;
            }
            FEntry& Inserted = Entries.Add(Pair.Key, Pair.Value);
            ++GlobalVersion;
            ++AddedCount;
            if (EnqueueWatcherLocked(Pair.Key, Inserted.Value)) {
                bShouldDrain = true;
            }
        }
    }

    if (AddedCount > 0) {
        GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】从源注册表增量继承了 %d 个新配置项。"), AddedCount);
    }
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
}

/**
 * @brief 注册默认值（仅未注册时写入）
 * @param Name 配置键
 * @param DefaultValue 默认值变体
 */
void FConfigRegistry::ApplyRegister(FName Name, FConfigVariant&& DefaultValue) {
    if (Name.IsNone()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置注册表】注册配置失败：配置键名不可为 NAME_None。"));
        return;
    }

    bool bEntryReadOnly = false;
    const TCHAR* TypeName = nullptr;
    bool bShouldDrain = false;
    {
        FWriteScopeLock WriteLock(RwLock);
        if (Entries.Contains(Name)) {
            return;
        }
        FEntry& Entry = Entries.Emplace(Name);
        Entry.Value = MoveTemp(DefaultValue);
        Entry.bReadOnly = FConfigPolicy::IsBuiltinReadOnlyKey(Name);
        ++GlobalVersion;

        bEntryReadOnly = Entry.bReadOnly;
        TypeName = Game::Config::GetVariantTypeName(Entry.Value);
        bShouldDrain = EnqueueWatcherLocked(Name, Entry.Value);
    }

    GAMECORE_LOG(
        LogGameCoreConfig,
        Verbose,
        TEXT("【配置注册表】注册配置项：键=[%s]，类型=[%s]，只读=%s"),
        *Name.ToString(),
        TypeName,
        bEntryReadOnly ? TEXT("是") : TEXT("否")
    );
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
}

/**
 * @brief 覆盖写入并广播订阅（只读键、非法键与类型变更均拒绝）
 * @param Name 配置键
 * @param NewValue 新值变体
 * @return 写入结果码
 */
ESetConfigResult FConfigRegistry::ApplySet(FName Name, FConfigVariant&& NewValue) {
    if (Name.IsNone()) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置注册表】设置配置失败：配置键名不可为 NAME_None。"));
        return ESetConfigResult::RejectedInvalidKey;
    }

    ESetConfigResult Result = ESetConfigResult::Applied;
    const TCHAR* ExistingTypeName = nullptr;
    const TCHAR* LoggedTypeName = nullptr;
    bool bShouldDrain = false;
    {
        FWriteScopeLock WriteLock(RwLock);
        FEntry* Entry = Entries.Find(Name);
        const bool bIsReadOnlyKey = (Entry != nullptr) ? Entry->bReadOnly : FConfigPolicy::IsBuiltinReadOnlyKey(Name);
        if (bIsReadOnlyKey) {
            Result = ESetConfigResult::RejectedReadOnly;
        } else if (Entry != nullptr && Entry->Value.GetIndex() != NewValue.GetIndex()) {
            ExistingTypeName = Game::Config::GetVariantTypeName(Entry->Value);
            LoggedTypeName = Game::Config::GetVariantTypeName(NewValue);
            Result = ESetConfigResult::RejectedTypeMismatch;
        } else {
            if (Entry == nullptr) {
                Entry = &Entries.Emplace(Name);
                Entry->bReadOnly = false;
            }
            Entry->Value = MoveTemp(NewValue);
            ++GlobalVersion;
            LoggedTypeName = Game::Config::GetVariantTypeName(Entry->Value);
            bShouldDrain = EnqueueWatcherLocked(Name, Entry->Value);
        }
    }

    if (Result == ESetConfigResult::RejectedReadOnly) {
        GAMECORE_LOG(LogGameCoreConfig, Warning, TEXT("【配置注册表】设置配置失败：只读配置键 [%s] 不可覆盖。"), *Name.ToString());
        return Result;
    }
    if (Result == ESetConfigResult::RejectedTypeMismatch) {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Warning,
            TEXT("【配置注册表】设置配置失败：键 [%s] 禁止变更已注册值类型（原类型=%s，新值类型=%s）。"),
            *Name.ToString(),
            ExistingTypeName,
            LoggedTypeName
        );
        return Result;
    }

    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】更新配置项：键=[%s]，类型=[%s]"), *Name.ToString(), LoggedTypeName);
    if (bShouldDrain) {
        Dispatcher.Drain();
    }
    return Result;
}

/**
 * @brief 在持有写锁的前提下将配置键关联订阅者的通知追加到派发器，若订阅列表已空则顺手清理条目
 * @param Name 配置键
 * @param Value 当前提交的配置值快照
 * @return 当前线程当选为 Drainer 返回 true
 */
bool FConfigRegistry::EnqueueWatcherLocked(FName Name, const FConfigVariant& Value) {
    if (const TSharedRef<FWatcherState>* Found = Watchers.Find(Name)) {
        if ((*Found)->IsEmpty()) {
            Watchers.Remove(Name);
            return false;
        }
        return (*Found)->Enqueue(FConfigVariant(Value), Dispatcher);
    }
    return false;
}

/**
 * @brief 单锁完成类型检查、可选初始值快照与订阅注册
 * @param Name 配置键
 * @param ExpectedTypeIndex 期望的变体类型索引
 * @param ExpectedTypeName 期望的类型可读名称
 * @param bCaptureInitialValue 是否同步捕获已有值快照
 * @param InListener 类型擦除回调
 * @return 注册与快照结果结构
 */
FConfigRegistry::FAddWatcherOutcome FConfigRegistry::AddWatcherInternal(
    FName Name,
    SIZE_T ExpectedTypeIndex,
    const TCHAR* ExpectedTypeName,
    bool bCaptureInitialValue,
    TFunction<void(const FConfigVariant&)> InListener
) {
    FAddWatcherOutcome Outcome;
    const TCHAR* ActualTypeName = nullptr;
    TSharedPtr<FWatcherState> State;
    uint64 SubscriptionId = 0;

    {
        FWriteScopeLock WriteLock(RwLock);
        if (const FEntry* Entry = Entries.Find(Name)) {
            if (Entry->Value.GetIndex() != ExpectedTypeIndex) {
                Outcome.bTypeMismatch = true;
                ActualTypeName = Game::Config::GetVariantTypeName(Entry->Value);
            } else if (bCaptureInitialValue) {
                Outcome.InitialRawValue = Entry->Value;
            }
        }
        if (!Outcome.bTypeMismatch) {
            if (const TSharedRef<FWatcherState>* Found = Watchers.Find(Name)) {
                State = *Found;
            } else {
                TSharedRef<FWatcherState> Created = MakeShared<FWatcherState>();
                Watchers.Add(Name, Created);
                State = Created;
            }
            SubscriptionId = State->AddListener(MoveTemp(InListener));
        }
    }

    if (Outcome.bTypeMismatch) {
        ReportTypeMismatch(Name, ActualTypeName, ExpectedTypeName, TEXT("已拒绝监听注册"), false);
        return Outcome;
    }

    GAMECORE_LOG(LogGameCoreConfig, Verbose, TEXT("【配置注册表】添加配置监听：键=[%s]，订阅 ID=%llu"), *Name.ToString(), SubscriptionId);
    Outcome.Subscription = FObserverStateBase::CreateSubscription(State.ToSharedRef(), SubscriptionId);
    return Outcome;
}

/**
 * @brief 清空全表条目与订阅状态（旧订阅快照移出锁外析构）
 */
void FConfigRegistry::ResetAll() {
    TMap<FName, TSharedRef<FWatcherState>> RetiredWatchers;
    {
        FWriteScopeLock WriteLock(RwLock);
        Entries.Reset();
        RetiredWatchers = MoveTemp(Watchers);
    }
    for (const TPair<FName, TSharedRef<FWatcherState>>& Pair : RetiredWatchers) {
        Pair.Value->ResetAll();
    }
}

/**
 * @brief 获取配置注册表的共享引用（推荐跨帧或持久持有，杜绝 World 销毁导致的悬垂崩溃）
 * @param WorldContextObject 关联的世界上下文对象（为空或对应世界正处于销毁期时返回全局根注册表）
 * @return 对应的配置注册表共享引用
 */
TSharedRef<FConfigRegistry> FConfigRegistry::GetShared(const UObject* WorldContextObject) {
    return FWorldTraits::Get().GetShared(WorldContextObject);
}

/**
 * @brief 获取配置注册表（支持 World 上下文路由与多实例隔离）
 * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根注册表）
 * @return 对应的配置注册表引用
 */
FConfigRegistry& FConfigRegistry::Get(const UObject* WorldContextObject) {
    return *GetShared(WorldContextObject);
}

/**
 * @brief 模块启动时在主线程初始化世界销毁清理委托
 */
void FConfigRegistry::InitializeWorldCleanup() {
    FWorldTraits::Get().InitializeWorldCleanup();
}

#if WITH_AUTOMATION_TESTS
/**
 * @brief 清空所有已缓存的 World 隔离注册表（专供自动化测试清理）
 */
void FConfigRegistry::ClearWorldRegistriesForTesting() {
    FWorldTraits::Get().ClearWorldInstancesForTesting();
}
#endif

/**
 * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 注册表并重置全局根表
 */
void FConfigRegistry::Shutdown() {
    FWorldTraits::Get().Shutdown();
}

/**
 * @brief 输出类型不匹配诊断日志并在支持断言的构建下触发 ensureAlwaysMsgf
 * @param Name 配置键
 * @param ActualTypeName 实际已注册类型名
 * @param ExpectedTypeName 本次期望类型名
 * @param ActionDescription 处理说明（如“已回退默认值”或“已拒绝监听注册”）
 * @param bThrottle 是否按节流输出日志
 */
void FConfigRegistry::ReportTypeMismatch(
    FName Name,
    const TCHAR* ActualTypeName,
    const TCHAR* ExpectedTypeName,
    const TCHAR* ActionDescription,
    bool bThrottle
) {
    if (bThrottle) {
        GAMECORE_LOG_THROTTLE(
            LogGameCoreConfig,
            Warning,
            1.0,
            TEXT("【配置注册表】键 [%s] 类型不匹配：已注册类型 %s，本次期望类型 %s，%s。"),
            *Name.ToString(),
            ActualTypeName,
            ExpectedTypeName,
            ActionDescription
        );
    } else {
        GAMECORE_LOG(
            LogGameCoreConfig,
            Error,
            TEXT("【配置注册表】键 [%s] 类型不匹配：已注册类型 %s，本次期望类型 %s，%s。"),
            *Name.ToString(),
            ActualTypeName,
            ExpectedTypeName,
            ActionDescription
        );
    }
#if DO_ENSURE
    ensureAlwaysMsgf(
        false,
        TEXT("【配置注册表】键 [%s] 类型不匹配：已注册类型 %s，本次期望类型 %s，%s。"),
        *Name.ToString(),
        ActualTypeName,
        ExpectedTypeName,
        ActionDescription
    );
#endif
}
