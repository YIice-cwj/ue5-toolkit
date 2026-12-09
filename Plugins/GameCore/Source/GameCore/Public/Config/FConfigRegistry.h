/**
 * @file FConfigRegistry.h
 * @brief 通用配置注册表（零依赖，跨项目复用）：读写分离 + 纯值语义 + 响应式订阅
 *
 * 设计思路：
 * - 并发：FRWLock 读写分离；全部读接口在锁内完成值拷贝后立即出锁；
 * - 类型安全：键不存在按 Fallback 正常回退；键存在但类型不匹配在非 Shipping 下 ensureAlwaysMsgf 告警；
 * - 只读键：Env.* 恒只读（不区分大小写），Shipping 下 Dev.* 只读，禁 GM 构建下 Feature.GM 只读；
 * - 响应式：WatchConfig 返回 [[nodiscard]] FObserverSubscription；锁内完成通知入队（保提交序）、出锁后由实例独立 FNotificationDispatcher 排空。
 */

#pragma once

#include "CoreMinimal.h"
#include "Misc/ScopeRWLock.h"

#include "Config/FConfigVariant.h"
#include "Listener/FNotificationDispatcher.h"
#include "Listener/FObserverSubscription.h"

/**
 * @brief 配置注册表（进程级全局根实例 + 基于 World 上下文的多实例 PIE 隔离）
 */
class GAMECORE_API FConfigRegistry {
public:
    using FConfigVariant = Game::Config::FConfigVariant;

    FConfigRegistry() = default;
    ~FConfigRegistry();

    FConfigRegistry(const FConfigRegistry&) = delete;
    FConfigRegistry& operator=(const FConfigRegistry&) = delete;
    FConfigRegistry(FConfigRegistry&&) = delete;
    FConfigRegistry& operator=(FConfigRegistry&&) = delete;

    /**
     * @brief 注册默认值（仅未注册时写入，已有值不覆盖）
     * @tparam T 支持类型
     * @param Name 配置键
     * @param DefaultValue 默认值
     */
    template<typename T>
    void RegisterConfig(FName Name, T DefaultValue);

    /**
     * @brief 运行时覆盖（无则注册），版本号自增并广播 WatchConfig 订阅
     * @tparam T 支持类型
     * @param Name 配置键
     * @param NewValue 新值
     * @return 写入结果码（只读键返回 RejectedReadOnly）
     */
    template<typename T>
    ESetConfigResult SetConfig(FName Name, T NewValue);

    /**
     * @brief 按值取值（未注册或类型不匹配返回 Fallback，无悬垂风险）
     * @tparam T 支持类型
     * @param Name 配置键
     * @param FallbackValue 未命中时的回退值
     * @return 当前值或 Fallback
     */
    template<typename T>
    [[nodiscard]] T GetConfig(FName Name, T FallbackValue = T{}) const;

    /**
     * @brief 按值取值（可选语义，未命中返回未设置）
     * @tparam T 支持类型
     * @param Name 配置键
     * @return 值可选对象
     */
    template<typename T>
    [[nodiscard]] TOptional<T> GetConfigOptional(FName Name) const;

    /**
     * @brief 订阅键变更（响应式热调，零轮询）
     * @tparam T 支持类型
     * @param Name 配置键
     * @param OnChanged 变更回调（收到新值）
     * @return RAII 订阅守卫，业务方必须持有；析构守卫即退订
     */
    template<typename T>
    [[nodiscard]] TSharedRef<FObserverSubscription> WatchConfig(FName Name, TFunction<void(const T&)> OnChanged);

    /**
     * @brief 获取已注册配置项总数
     * @return 配置项数量
     */
    [[nodiscard]] int32 Num() const;

    /**
     * @brief 查询注册表是否为空
     * @return 无注册项返回 true
     */
    [[nodiscard]] bool IsEmpty() const;

    /**
     * @brief 获取所有已注册配置键名列表
     * @param OutKeys 接收键名的输出数组
     * @return 已注册配置项数量
     */
    int32 GetRegisteredKeys(TArray<FName>& OutKeys) const;

    /**
     * @brief 查询配置键是否已注册
     * @param Name 配置键
     * @return 已注册返回 true
     */
    [[nodiscard]] bool IsRegistered(FName Name) const;

    /**
     * @brief 查询指定配置键在当前构建配置下是否属于只读保护键
     * @param Name 配置键
     * @return 属于只读键返回 true
     */
    [[nodiscard]] bool IsReadOnly(FName Name) const;

    /**
     * @brief 按类型擦除变体获取已注册配置值快照（未注册时返回空可选值）
     * @param Name 配置键
     * @return 变体可选对象
     */
    [[nodiscard]] TOptional<FConfigVariant> GetRawConfigOptional(FName Name) const;

    /**
     * @brief 获取全局版本号（每次注册/覆盖/新增继承自增）
     * @return 当前版本号
     */
    [[nodiscard]] uint32 GetVersion() const noexcept;

    /**
     * @brief 从另一个配置注册表增量继承缺失条目（保留本表已有覆盖值，保持版本号单调递增并通知新增键订阅者）
     * @param Other 源注册表引用
     */
    void InheritFrom(const FConfigRegistry& Other);

    /**
     * @brief 获取配置注册表的共享指针（推荐跨帧或持久持有，杜绝 World 销毁导致的悬垂崩溃）
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根注册表）
     * @return 对应的配置注册表强引用共享指针
     */
    [[nodiscard]] static TSharedPtr<FConfigRegistry> GetShared(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取配置注册表（支持 World 上下文路由与多实例隔离）
     * @param WorldContextObject 关联的世界上下文对象（为空时返回全局根注册表）
     * @return 对应的配置注册表引用
     * @warning 返回裸引用随 World 销毁可能失效，仅限当前调用栈临时使用，持久持有请用 GetShared()。
     */
    [[nodiscard]] static FConfigRegistry& Get(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 模块启动时在主线程初始化世界销毁清理委托
     */
    static void InitializeWorldCleanup();

#if WITH_AUTOMATION_TESTS
    /**
     * @brief 清空所有已缓存的 World 隔离注册表（专供自动化测试清理）
     */
    static void ClearWorldRegistriesForTesting();
#endif

    /**
     * @brief 模块卸载清理：解绑世界销毁全局委托、释放全部 World 注册表并重置全局根表
     */
    static void Shutdown();

private:
    struct FEntry {
        FConfigVariant Value;
        bool bReadOnly = false;
    };

    class FWatcherState;

    /**
     * @brief 注册默认值（仅未注册时写入）
     * @param Name 配置键
     * @param DefaultValue 默认值变体
     */
    void ApplyRegister(FName Name, FConfigVariant&& DefaultValue);

    /**
     * @brief 覆盖写入并广播订阅（只读键拒绝）
     * @param Name 配置键
     * @param NewValue 新值变体
     * @return 写入结果码
     */
    ESetConfigResult ApplySet(FName Name, FConfigVariant&& NewValue);

    /**
     * @brief 注册键订阅（懒创建订阅状态）
     * @param Name 配置键
     * @param InListener 类型擦除回调（变体入参，内部按类型提取）
     * @return RAII 订阅守卫
     */
    TSharedRef<FObserverSubscription> AddWatcher(FName Name, TFunction<void(const FConfigVariant&)> InListener);

    /**
     * @brief 清理全表条目与订阅状态（模块关闭及析构安全收口）
     */
    void ResetAll();

    /**
     * @brief 组装类型不匹配告警文案
     * @tparam T 期望类型
     * @param Name 配置键
     * @param InValue 已注册值变体
     * @return 告警文案（含键名与实际/期望类型）
     */
    template<typename T>
    static FString DescribeMismatch(FName Name, const FConfigVariant& InValue);

private:
    mutable FRWLock RwLock;
    TMap<FName, FEntry> Entries;
    TMap<FName, TSharedPtr<FWatcherState>> Watchers;
    uint32 GlobalVersion = 0;
    mutable FNotificationDispatcher Dispatcher;
};

template<typename T>
void FConfigRegistry::RegisterConfig(FName Name, T DefaultValue) {
    ApplyRegister(Name, FConfigVariant(TInPlaceType<T>{}, MoveTemp(DefaultValue)));
}

template<typename T>
ESetConfigResult FConfigRegistry::SetConfig(FName Name, T NewValue) {
    return ApplySet(Name, FConfigVariant(TInPlaceType<T>{}, MoveTemp(NewValue)));
}

template<typename T>
T FConfigRegistry::GetConfig(FName Name, T FallbackValue) const {
    return GetConfigOptional<T>(Name).Get(FallbackValue);
}

template<typename T>
TOptional<T> FConfigRegistry::GetConfigOptional(FName Name) const {
    FReadScopeLock ReadLock(RwLock);
    const FEntry* Entry = Entries.Find(Name);
    if (Entry == nullptr) {
        return TOptional<T>();
    }
    if (const T* Value = Entry->Value.template TryGet<T>()) {
        return TOptional<T>(*Value);
    }
    ensureAlwaysMsgf(false, TEXT("%s"), *DescribeMismatch<T>(Name, Entry->Value));
    return TOptional<T>();
}

template<typename T>
TSharedRef<FObserverSubscription> FConfigRegistry::WatchConfig(FName Name, TFunction<void(const T&)> OnChanged) {
    if (!OnChanged) {
        return MakeShared<FObserverSubscription>();
    }
    {
        FReadScopeLock ReadLock(RwLock);
        if (const FEntry* Entry = Entries.Find(Name)) {
            if (Entry->Value.template TryGet<T>() == nullptr) {
                ensureAlwaysMsgf(false, TEXT("%s"), *DescribeMismatch<T>(Name, Entry->Value));
                return MakeShared<FObserverSubscription>();
            }
        }
    }
    return AddWatcher(Name, [Name, Callback = MoveTemp(OnChanged)](const FConfigVariant& InValue) {
        if (const T* Value = InValue.template TryGet<T>()) {
            Callback(*Value);
        } else {
            ensureAlwaysMsgf(false, TEXT("%s"), *FConfigRegistry::DescribeMismatch<T>(Name, InValue));
        }
    });
}

template<typename T>
FString FConfigRegistry::DescribeMismatch(FName Name, const FConfigVariant& InValue) {
    const FConfigVariant ExpectedProbe(TInPlaceType<T>{}, T{});
    return FString::Printf(
        TEXT("【配置注册表】键 [%s] 类型不匹配：已注册类型 %s，本次期望类型 %s，已回退默认值。"),
        *Name.ToString(),
        Game::Config::GetVariantTypeName(InValue),
        Game::Config::GetVariantTypeName(ExpectedProbe)
    );
}
