/**
 * @file FByteSpanWriter.h
 * @brief 零堆分配连续内存二进制切片写入器（支持 LEB128/ZigZag、零拷贝 UTF-8 直写与黏性错误短路）
 */

#pragma once

#include "CoreMinimal.h"
#include "Containers/ArrayView.h"
#include "Containers/StringView.h"

#include <type_traits>

/**
 * @brief 零堆分配连续内存二进制切片写入器
 */
class GAMECORE_API FByteSpanWriter {
public:
    constexpr FByteSpanWriter() noexcept = default;

    /**
     * @brief 构造函数
     * @param InBuffer 目标内存切片
     */
    constexpr explicit FByteSpanWriter(TArrayView<uint8> InBuffer) noexcept
        : Buffer(InBuffer)
        , WriteOffset(0)
        , bHasError(false) {
    }

    /**
     * @brief 写入平凡标量数据（整数、浮点、枚举，排除指针与 C 风格数组）
     * @tparam T 平凡可复制非指针非数组类型
     * @param Value 待写入数值
     * @return 容量充足以完成写入返回 true，溢出返回 false
     */
    template <typename T>
    requires (std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && !std::is_array_v<T>)
    bool Write(const T& Value) noexcept {
        if (bHasError || static_cast<size_t>(sizeof(T)) > static_cast<size_t>(Buffer.Num() - WriteOffset)) {
            bHasError = true;
            return false;
        }
        if constexpr (std::is_same_v<T, bool>) {
            const uint8 BoolByte = Value ? 1U : 0U;
            Buffer[WriteOffset++] = BoolByte;
        } else {
            FMemory::Memcpy(Buffer.GetData() + WriteOffset, &Value, sizeof(T));
            WriteOffset += static_cast<int32>(sizeof(T));
        }
        return true;
    }

    /**
     * @brief 批量写入原始字节数据
     * @param Data 源数据指针
     * @param ByteCount 写入字节数
     * @return 成功写入返回 true，负数长度、空指针、已有错误或空间不足返回 false
     */
    bool WriteBytes(const void* Data, int32 ByteCount) noexcept {
        if (bHasError || ByteCount < 0) {
            bHasError = true;
            return false;
        }
        if (ByteCount == 0) {
            return true;
        }
        if (Data == nullptr || ByteCount > (Buffer.Num() - WriteOffset)) {
            bHasError = true;
            return false;
        }
        FMemory::Memcpy(Buffer.GetData() + WriteOffset, Data, ByteCount);
        WriteOffset += ByteCount;
        return true;
    }

    /**
     * @brief 写入 LEB128 变长 32 位无符号整数（失败时自动回滚写入游标）
     * @param Value 待编码 32 位无符号整数
     * @return 成功写入返回 true，容量不足或已有错误返回 false
     */
    bool WriteVarUInt32(uint32 Value) noexcept {
        return WriteVarUIntImpl(Value);
    }

    /**
     * @brief 写入 ZigZag 编码变长 32 位有符号整数
     * @param Value 待编码 32 位有符号整数
     * @return 成功写入返回 true，容量不足返回 false
     */
    bool WriteVarInt32(int32 Value) noexcept {
        const uint32 Encoded = (static_cast<uint32>(Value) << 1) ^ (static_cast<uint32>(Value >> 31));
        return WriteVarUInt32(Encoded);
    }

    /**
     * @brief 写入 LEB128 变长 64 位无符号整数（失败时自动回滚写入游标）
     * @param Value 待编码 64 位无符号整数
     * @return 成功写入返回 true，容量不足或已有错误返回 false
     */
    bool WriteVarUInt64(uint64 Value) noexcept {
        return WriteVarUIntImpl(Value);
    }

    /**
     * @brief 写入 ZigZag 编码变长 64 位有符号整数
     * @param Value 待编码 64 位有符号整数
     * @return 成功写入返回 true，容量不足返回 false
     */
    bool WriteVarInt64(int64 Value) noexcept {
        const uint64 Encoded = (static_cast<uint64>(Value) << 1) ^ (static_cast<uint64>(Value >> 63));
        return WriteVarUInt64(Encoded);
    }

    /**
     * @brief 零堆分配写入已有 UTF-8 字节视图（带变长 32 位字节长度前缀，失败时自动回滚游标）
     * @param Utf8View UTF-8 只读字节切片
     * @return 成功写入返回 true，容量不足或已有错误返回 false
     */
    bool WriteUtf8Span(TConstArrayView<UTF8CHAR> Utf8View) noexcept {
        if (bHasError) {
            return false;
        }
        const int32 SavedOffset = WriteOffset;
        const uint32 ByteLen = static_cast<uint32>(Utf8View.Num());
        if (!WriteVarUInt32(ByteLen) || !WriteBytes(Utf8View.GetData(), Utf8View.Num())) {
            WriteOffset = SavedOffset;
            return false;
        }
        return true;
    }

    /**
     * @brief 真正零堆分配原位转码并写入 UTF-8 格式字符串切片（失败时自动回滚写入游标）
     * @param Str 字符串视图
     * @return 成功写入返回 true，容量不足或已有错误返回 false
     */
    bool WriteString(FStringView Str) noexcept {
        if (bHasError) {
            return false;
        }
        const int32 Length = Str.Len();
        if (Length == 0) {
            return WriteVarUInt32(0U);
        }
        const int32 SavedOffset = WriteOffset;
        const int32 ByteLen = FPlatformString::ConvertedLength<UTF8CHAR>(Str.GetData(), Length);
        if (!WriteVarUInt32(static_cast<uint32>(ByteLen))) {
            WriteOffset = SavedOffset;
            return false;
        }
        if (ByteLen > (Buffer.Num() - WriteOffset)) {
            WriteOffset = SavedOffset;
            bHasError = true;
            return false;
        }
        FPlatformString::Convert(reinterpret_cast<UTF8CHAR*>(Buffer.GetData() + WriteOffset), ByteLen, Str.GetData(), Length);
        WriteOffset += ByteLen;
        return true;
    }

    /**
     * @brief 流式写入平凡标量运算符（支持链式连续序列化）
     * @tparam T 平凡可复制非指针非数组类型
     * @param Value 待写入值
     * @return 自身引用
     */
    template <typename T>
    requires (std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && !std::is_array_v<T>)
    FByteSpanWriter& operator<<(const T& Value) noexcept {
        Write(Value);
        return *this;
    }

    /**
     * @brief 流式写入 C 风格字符串字面量运算符（统一转 UTF-8 带长度前缀写入，避免数组 memcpy）
     * @param Str 以 null 结尾的宽字符串指针
     * @return 自身引用
     */
    FByteSpanWriter& operator<<(const TCHAR* Str) noexcept {
        WriteString(FStringView(Str));
        return *this;
    }

    /**
     * @brief 流式写入字符串视图运算符
     * @param Str 字符串视图
     * @return 自身引用
     */
    FByteSpanWriter& operator<<(FStringView Str) noexcept {
        WriteString(Str);
        return *this;
    }

    /**
     * @brief 流式写入 FString 运算符
     * @param Str 字符串引用
     * @return 自身引用
     */
    FByteSpanWriter& operator<<(const FString& Str) noexcept {
        WriteString(FStringView(Str));
        return *this;
    }

    /**
     * @brief 重置写游标与错误状态
     */
    constexpr void Reset() noexcept {
        WriteOffset = 0;
        bHasError = false;
    }

    /**
     * @brief 清除黏性错误状态
     */
    constexpr void ClearError() noexcept {
        bHasError = false;
    }

    /**
     * @brief 查询流是否处于健康状态（未发生溢出或写入失败）
     * @return 健康返回 true
     */
    [[nodiscard]] constexpr bool IsOk() const noexcept {
        return !bHasError;
    }

    /**
     * @brief 查询流是否已发生写入错误
     * @return 发生错误返回 true
     */
    [[nodiscard]] constexpr bool HasError() const noexcept {
        return bHasError;
    }

    /**
     * @brief 获取已写入字节数
     * @return 字节偏移量
     */
    [[nodiscard]] constexpr int32 GetBytesWritten() const noexcept {
        return WriteOffset;
    }

    /**
     * @brief 获取剩余可写字节数（与 FByteSpanReader::GetRemainingBytes 对称统一）
     * @return 剩余字节数
     */
    [[nodiscard]] constexpr int32 GetRemainingBytes() const noexcept {
        return Buffer.Num() - WriteOffset;
    }

    /**
     * @brief 获取已写入有效数据的只读切片
     * @return 只读字节切片
     */
    [[nodiscard]] constexpr TArrayView<const uint8> GetWrittenSpan() const noexcept {
        return MakeArrayView(Buffer.GetData(), WriteOffset);
    }

    /**
     * @brief 获取剩余未写入缓冲区的可变切片
     * @return 可变字节切片
     */
    [[nodiscard]] constexpr TArrayView<uint8> GetRemainingSpan() noexcept {
        return MakeArrayView(Buffer.GetData() + WriteOffset, Buffer.Num() - WriteOffset);
    }

private:
    /**
     * @brief 统一单循环 LEB128 变长无符号整数写入实现（容量不足时回滚写入游标）
     * @tparam TUInt 目标无符号整数类型
     * @param Value 待编码无符号整数
     * @return 写入成功返回 true
     */
    template <typename TUInt>
    bool WriteVarUIntImpl(TUInt Value) noexcept {
        if (bHasError) {
            return false;
        }
        const int32 SavedOffset = WriteOffset;
        do {
            uint8 Byte = static_cast<uint8>(Value & static_cast<TUInt>(0x7F));
            Value >>= 7;
            if (Value != static_cast<TUInt>(0)) {
                Byte |= 0x80U;
            }
            if (WriteOffset >= Buffer.Num()) {
                WriteOffset = SavedOffset;
                bHasError = true;
                return false;
            }
            Buffer[WriteOffset++] = Byte;
        } while (Value != static_cast<TUInt>(0));
        return true;
    }

private:
    TArrayView<uint8> Buffer;
    int32 WriteOffset = 0;
    bool bHasError = false;
};
