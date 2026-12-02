# GameData 动态持久化与存档架构

## 1. 设计目标

1. **子系统零业务字段**：`USaveGameSubsystem` 不感知等级、金币、背包等任何具体数据。
2. **段化保存与迁移**：业务方按段注册保存/加载委托，段版本由业务方解释与迁移。
3. **原子写保护**：先写 `.sav.tmp`，成功后再原子替换 `.sav`，防止断电导致旧档损毁。
4. **真异步 I/O**：主线程只捕获段字节，磁盘读写与替换在后台线程执行。
5. **损坏档前置拒绝**：读取前校验文件 magic 与最小头长度，避免引擎反序列化断言。
6. **云端无缝同步**：支持将本地快照一键上行备份至云端，并从云端安全拉取、校验防篡改、原子落盘与内存热应用。

---

## 2. 数据结构

```cpp
USTRUCT(BlueprintType)
struct FGameSaveSlotMetadata {
    FString SlotName;
    FDateTime SaveTimestamp;
    int32 ArchiveVersion = 1;
};

USTRUCT(BlueprintType)
struct FGameSaveSegmentPayload {
    int32 SegmentVersion = 0;
    TArray<uint8> Bytes;
};

UCLASS(BlueprintType)
class UGameSaveArchive : public USaveGame {
    FGameSaveSlotMetadata Metadata;
    TMap<FName, FGameSaveSegmentPayload> Segments;
};
```

- `UGameSaveArchive` 可派生出带额外字段的存档类，并通过 `SetSaveGameClass` 替换。
- 每个段独立版本，互不影响；新增段不要求旧档升级。

```cpp
struct FGameSaveSegment {
    FName SegmentName;
    int32 SegmentVersion = 1;
    TFunction<void(FArchive&)> Save;
    TFunction<bool(FArchive&, int32 StoredVersion)> Load;
};
```

---

## 3. 保存流程

```mermaid
sequenceDiagram
    participant Game as 业务系统
    participant SaveSys as USaveGameSubsystem
    participant Disk as Saved/SaveGames

    Game->>SaveSys: RegisterSegment(Segment)
    Game->>SaveSys: SaveGameToSlotAsync("Slot_1")
    SaveSys->>SaveSys: 主线程逐段调用 Save，写入内存段字节
    SaveSys->>Disk: 后台写 Slot_1.sav.tmp
    Disk-->>SaveSys: 写入成功
    SaveSys->>Disk: 原子替换 Slot_1.sav
    SaveSys-->>Game: OnSaveComplete(Slot_1, true)
```

- 同步版本 `SaveGameToSlot` 使用同一段捕获与原子写路径，仅省去线程切换。
- 任一段保存委托抛出/失败时整次保存失败，不产生半成品正式档。

---

## 4. 加载与迁移流程

1. 读取 `.sav`；缺失或文件内容截断/损坏时自动尝试 `.sav.tmp` 抢救。
2. 校验文件类型 tag 与最小长度（`>= 64` 字节），失败返回带 `Game::DataErrorCodes::CorruptedSaveFile` 的 `TGameStatusResult::Failure` 并输出告警/错误诊断日志。
3. 反序列化 `UGameSaveArchive` 并先执行归档版本校验（`1 <= ArchiveVersion <= CurrentArchiveVersion`）与全段只读版本兼容性预检（`ValidateArchiveCompatibility`，要求 `1 <= StoredVersion <= CurrentSegmentVersion`），再遍历已注册段应用。
4. 对每个段：
   - 落盘版本 == 当前版本：直接 `Load`。
   - 落盘版本 < 当前版本：调用 `Load(Ar, StoredVersion)`，由业务方迁移。
   - 落盘版本 > 当前版本：在只读预检阶段即整档拒绝，返回 `SegmentVersionMismatch` 失败并记录 Error，业务内存状态零半改写。
   - 任意段 `Load` 返回 `false` 或读取出错：`FSaveGameSegmentRegistry::ApplyArchive` 自动按预拍内存快照逆序回滚前序已写段，避免业务内存处于新旧混杂半写入状态。
   - 档中缺少该段：跳过（新增段向后兼容）。
5. 全部段成功后返回 `TGameStatusResult<void>::Success()`；异步路径在后台读盘后回主线程应用。同槽位仅最新异步加载请求可反序列化并应用业务段，任何同步/异步保存、同步加载、云端热应用或删除槽位均会使在途旧异步加载代次失效。

---

## 5. 槽位安全

- 默认拒绝：空名、长度 > 64、首尾空白、控制字符或包含 `/`、`\`、`.`、`:`、`*`、`?`、`"`、`<`、`>`、`|`。
- `SetAllowedSlotNames` 可进一步限定可用槽位（例如只允许 `Slot_1` ~ `Slot_3`）。
- `DeleteSaveSlot` 同时清理残留 `.sav.tmp`，并单调推进槽位签发与已提交高水位（`NextWatermark = Max(CurrentIssued, Committed) + 1`，同步写回 `CurrentIssued` 与 `Committed`），使后续代次严格递增且不复用历史代次；写入门禁同时校验 `*Committed >= SaveGeneration || *Issued > SaveGeneration`，拦截全部过期与已被更新签发超越的旧写，彻底根治 ABA 并发穿透；仅当删盘成功或槽位不存在时才清理内存未知保留段缓存；读取失败分支显式重置输出缓冲。

---

## 6. 逃生口

需要保存非分段结构时：

```cpp
(void)SaveSubsystem->SaveObjectToSlot(TEXT("Settings"), MySettingsObject);
TGameStatusResult<UMySettings*> LoadRes = SaveSubsystem->LoadObjectFromSlot<UMySettings>(TEXT("Settings"));
```

---

## 7. 云端存档网络同步与热应用 (`UGameCloudSaveSubsystem`)

```mermaid
sequenceDiagram
    participant Game as 业务系统 / UI
    participant Cloud as UGameCloudSaveSubsystem
    participant FileIO as FSaveGameFileIO
    participant Net as UGameNetServiceSubsystem
    participant SaveSys as USaveGameSubsystem

    Note over Game,Net: 1. 云端上传流程
    Game->>Cloud: UploadSlotAsync("Slot_1")
    Cloud->>FileIO: ReadSlotBytes("Slot_1") [含头部校验与损坏恢复]
    Cloud->>Net: SendStructRequest(UploadReq, MsgId=201)
    Net-->>Cloud: UploadRsp(bSuccess=true)
    Cloud-->>Game: Callback(Success)

    Note over Game,Net: 2. 云端拉取与自动热应用（Staging 先校验再原子提交）
    Game->>Cloud: DownloadSlotAsync("Slot_1", bAutoApply=true) [派发期签发 RequestGeneration]
    Cloud->>Net: SendStructRequest(DownloadReq, MsgId=203, EffectiveToken)
    Net-->>Cloud: DownloadRsp(Bytes)
    Cloud->>SaveSys: ValidateDownloadedBytes(HasValidSaveGameHeader + DeserializeAndValidateArchive)
    Cloud->>FileIO: WriteStagedSlotBytes("Slot_1", Bytes, Id, RequestGen) [后台写独立暂存文件]
    Cloud->>SaveSys: ApplyArchiveToSegments("Slot_1", Archive) [主线程事务性热应用]
    Cloud->>FileIO: CommitStagedSlotFile("Slot_1", StagingPath, RequestGen) [原子换入 .sav]
    Cloud-->>Game: Callback(Success)
```

- **分层边界**：网络同步由 `GameData` 模块持有，底层 `GameDataCore` 继续保持零网络依赖；
- **防坏包与热应用失败保护本地档**：云端返回字节在接触正式 `.sav` 前先通过 `ValidateDownloadedBytes`（`HasValidSaveGameHeader` + `DeserializeAndValidateArchive`）；当 `bAutoApplyToSubsystem = true` 时，后台先写入独立暂存文件，待主线程 `ApplyArchiveToSegments` 事务性热应用全部通过后再经 `CommitStagedSlotFile` 原子换入正式 `.sav`（任一段加载失败时自动回滚内存并删除暂存文件，本地健康 `.sav` 毫发无损）；
- **派发期单调代次与协同取消**：下载在请求派发时即调用 `FSaveGameFileIO::IssueSlotSaveGeneration` 签发 `RequestGeneration`，并将 `EffectiveToken` 透传至 `SendStructRequest` 实现立即取消；若在途或写盘期间该槽位被更新的本地保存或删槽超越，自动清理暂存并跳过热应用返回 `Cancelled`，杜绝内存与磁盘脑裂；
- **零二次读盘热应用**：拉取校验通过后直接复用内存中已反序列化的 `UGameSaveArchive` 热应用至已注册段，无需落盘后二次读盘。
