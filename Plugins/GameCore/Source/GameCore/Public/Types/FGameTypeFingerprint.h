/**
 * @file FGameTypeFingerprint.h
 * @brief 跨动态库稳定的编译期类型指纹（零运行时开销与零线程静态初始化锁）
 */

#pragma once

#include "CoreMinimal.h"

#include <type_traits>

#include "Types/GameHashUtils.h"

namespace Game::Core {

/**
 * @brief 可选显式类型名称特征模板（允许对特定类型特化固定名称以跨越不同编译器签名格式或跨端持久化）
 * @tparam T 规范化后的目标类型
 */
template <typename T>
struct TGameCustomTypeFingerprint {
    static constexpr const char* TypeName = nullptr;
};

namespace Private {

/**
 * @brief 内部规范化类型签名编译期哈希计算器（T 已剥离 cv 与引用限定符，自动消解 typedef/using 别名差异）
 * @tparam TCanonical 规范化后的底层类型
 * @return 64 位稳定编译期哈希指纹
 * @warning 默认分支基于编译器内建签名字符串生成 64 位编译期指纹，仅限同一编译器与同一平台进程内使用；
 *          禁止将默认指纹直接持久化至磁盘或跨异构平台网络传输。若需跨编译器/跨端一致指纹，请特化 TGameCustomTypeFingerprint<T>。
 */
template <typename TCanonical>
[[nodiscard]] consteval uint64 GetCanonicalTypeFingerprint() noexcept {
    if constexpr (TGameCustomTypeFingerprint<TCanonical>::TypeName != nullptr) {
        constexpr const char* CustomName = TGameCustomTypeFingerprint<TCanonical>::TypeName;
        return Game::Hash::HashAnsi64(CustomName, Game::Hash::StrLenAnsi(CustomName));
    } else {
#if defined(_MSC_VER)
        constexpr const char* TypeSignature = __FUNCSIG__;
        return Game::Hash::HashAnsi64(TypeSignature, sizeof(__FUNCSIG__) - 1);
#elif defined(__clang__) || defined(__GNUC__)
        constexpr const char* TypeSignature = __PRETTY_FUNCTION__;
        return Game::Hash::HashAnsi64(TypeSignature, sizeof(__PRETTY_FUNCTION__) - 1);
#else
        #error "当前编译器不支持编译期类型签名反射，请为目标类型特化 TGameCustomTypeFingerprint<T>。"
#endif
    }
}

}  // namespace Private

/**
 * @brief 获取类型指纹（编译期求值，剥离 cv/引用与类型别名，同编译期配置下跨 DLL/dylib 一致）
 * @tparam T 目标类型
 * @return 64 位编译期类型指纹
 */
template <typename T>
[[nodiscard]] consteval uint64 GetTypeFingerprint() noexcept {
    using FCanonicalType = std::remove_cvref_t<T>;
    return Private::GetCanonicalTypeFingerprint<FCanonicalType>();
}

}  // namespace Game::Core
