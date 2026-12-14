/**
 * @file UConfigBPLibrary.h
 * @brief 配置注册表 Blueprint 反射变体桥接（模板注册表对 BP 不可见，经本库暴露）
 */

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Kismet/BlueprintFunctionLibrary.h"

#include "UConfigBPLibrary.generated.h"

/**
 * @brief 配置注册表蓝图桥接库（按值取值，未注册返回默认值，支持 World 上下文隔离）
 */
UCLASS()
class GAMECORE_API UConfigBPLibrary : public UBlueprintFunctionLibrary {
    GENERATED_BODY()

public:
    /**
     * @brief 按值获取布尔型配置
     * @param Key 配置键名称
     * @param bDefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的布尔值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool GetConfigBool(FName Key, bool bDefaultValue = false, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取 32 位整型配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 int32 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static int32 GetConfigInt(FName Key, int32 DefaultValue = 0, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取 64 位整型配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 int64 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static int64 GetConfigInt64(FName Key, int64 DefaultValue = 0, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取单精度浮点型配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 float 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static float GetConfigFloat(FName Key, float DefaultValue = 0.0f, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取双精度浮点型配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 double 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static double GetConfigDouble(FName Key, double DefaultValue = 0.0, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取字符串配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 FString 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static FString GetConfigString(FName Key, const FString& DefaultValue = TEXT(""), const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取名称类型配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 FName 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static FName GetConfigName(FName Key, FName DefaultValue = NAME_None, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取三维向量配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 FVector 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static FVector GetConfigVector(FName Key, FVector DefaultValue = FVector::ZeroVector, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取旋转体配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 FRotator 值或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static FRotator GetConfigRotator(FName Key, FRotator DefaultValue = FRotator::ZeroRotator, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 按值获取 GameplayTag 标签配置
     * @param Key 配置键名称
     * @param DefaultValue 未注册或类型不匹配时的回退默认值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置的 FGameplayTag 标签或回退默认值
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static FGameplayTag GetConfigGameplayTag(FName Key, FGameplayTag DefaultValue = FGameplayTag(), const UObject* WorldContextObject = nullptr);

    /**
     * @brief 查询配置键是否已注册
     * @param Key 配置键名称
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 若已注册返回 true，否则返回 false
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool IsConfigRegistered(FName Key, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 查询配置键在当前构建下是否属于只读保护键
     * @param Key 配置键名称
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 只读返回 true
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool IsConfigReadOnly(FName Key, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入布尔型配置
     * @param Key 配置键名称
     * @param bValue 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigBool(FName Key, bool bValue, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入 32 位整型配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigInt(FName Key, int32 Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入 64 位整型配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigInt64(FName Key, int64 Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入单精度浮点型配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigFloat(FName Key, float Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入双精度浮点型配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigDouble(FName Key, double Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入字符串配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigString(FName Key, const FString& Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入名称类型配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigName(FName Key, FName Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入三维向量配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigVector(FName Key, FVector Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入旋转体配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigRotator(FName Key, FRotator Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 运行时覆盖写入 GameplayTag 标签配置
     * @param Key 配置键名称
     * @param Value 新配置值
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 写入成功返回 true，被只读拦截、类型不匹配或键名无效返回 false
     */
    UFUNCTION(BlueprintCallable, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static bool SetConfigGameplayTag(FName Key, FGameplayTag Value, const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取当前配置注册表全局版本号
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 当前版本号
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static int64 GetConfigVersion(const UObject* WorldContextObject = nullptr);

    /**
     * @brief 获取当前已注册配置项总数
     * @param WorldContextObject 世界上下文对象（蓝图隐式绑定）
     * @return 配置项总数
     */
    UFUNCTION(BlueprintPure, Category = "GameCore|Config", meta = (WorldContext = "WorldContextObject"))
    static int32 GetRegisteredConfigCount(const UObject* WorldContextObject = nullptr);
};
