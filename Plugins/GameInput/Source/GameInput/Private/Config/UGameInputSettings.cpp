/**
 * @file UGameInputSettings.cpp
 * @brief GameInput 全局项目配置实现
 */

#include "Config/UGameInputSettings.h"

FName UGameInputSettings::GetCategoryName() const {
    return FName(TEXT("Game"));
}
