/**
 * @file InputDeviceTrackerTest.cpp
 * @brief FInputDeviceTracker 纯状态机死区、位移阈值与冷却防抖单元测试
 */

#include "Device/FInputDeviceTracker.h"

#if WITH_AUTOMATION_TESTS

#include <limits>

#include "Device/FGameInputPreprocessor.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FGameInputDeviceTrackerPolicyTest,
    "Game.Input.Device.TrackerPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

/**
 * @brief 验证设备状态机的摇杆死区、鼠标累计位移阈值、冷却防抖与手柄家族继承语义
 * @param Parameters 自动化测试参数
 * @return 全部断言通过返回 true
 */
bool FGameInputDeviceTrackerPolicyTest::RunTest([[maybe_unused]] const FString& Parameters) {
    FInputDeviceTrackerConfig Config;
    Config.AnalogDeadZone = 0.25f;
    Config.MouseMoveThresholdPx = 16.0f;
    Config.SwitchCooldownSeconds = 0.15;

    FInputDeviceTracker Tracker(Config);
    TestEqual(TEXT("初始设备为 Unknown"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Unknown);
    TestEqual(TEXT("初始手柄家族为 None"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::None);

    FGameInputDeviceEvent InvalidEvent;
    InvalidEvent.SourceDevice = EGameInputDeviceType::Unknown;
    TestFalse(TEXT("Unknown 设备事件被忽略"), Tracker.ProcessEvent(InvalidEvent));

    FGameInputDeviceEvent KeyEvent;
    KeyEvent.EventType = EGameInputRawEventType::KeyDown;
    KeyEvent.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    KeyEvent.TimestampSeconds = 1.0;
    KeyEvent.ReasonName = TEXT("W");
    TestTrue(TEXT("首次键盘按下立即切换为 KeyboardMouse"), Tracker.ProcessEvent(KeyEvent));
    TestEqual(TEXT("当前设备应为 KeyboardMouse"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::KeyboardMouse);

    FGameInputDeviceEvent DriftAnalog;
    DriftAnalog.EventType = EGameInputRawEventType::AnalogAxis;
    DriftAnalog.SourceDevice = EGameInputDeviceType::Gamepad;
    DriftAnalog.SourceGamepadFamily = EGameGamepadFamily::Xbox;
    DriftAnalog.AnalogAbsValue = 0.20f;
    DriftAnalog.TimestampSeconds = 2.0;
    TestFalse(TEXT("低于死区 0.25 的摇杆漂移不触发切换"), Tracker.ProcessEvent(DriftAnalog));
    TestEqual(TEXT("设备仍保持 KeyboardMouse"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::KeyboardMouse);

    FGameInputDeviceEvent ValidAnalog = DriftAnalog;
    ValidAnalog.AnalogAbsValue = 0.40f;
    ValidAnalog.TimestampSeconds = 2.05;
    TestTrue(TEXT("超过死区与冷却时间后切换为 Xbox 手柄"), Tracker.ProcessEvent(ValidAnalog));
    TestEqual(TEXT("当前设备为 Gamepad"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Gamepad);
    TestEqual(TEXT("当前手柄家族为 Xbox"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::Xbox);

    FGameInputDeviceEvent RapidMouseClick;
    RapidMouseClick.EventType = EGameInputRawEventType::MouseButton;
    RapidMouseClick.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    RapidMouseClick.TimestampSeconds = 2.10;
    TestFalse(TEXT("处于 0.15s 冷却窗口内的点击不触发频繁回切"), Tracker.ProcessEvent(RapidMouseClick));

    FGameInputDeviceEvent SmallMouseMove;
    SmallMouseMove.EventType = EGameInputRawEventType::MouseMove;
    SmallMouseMove.SourceDevice = EGameInputDeviceType::KeyboardMouse;
    SmallMouseMove.MouseDelta = FVector2D(6.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.0;
    TestFalse(TEXT("累计鼠标位移 6px < 16px 不触发回切"), Tracker.ProcessEvent(SmallMouseMove));

    SmallMouseMove.MouseDelta = FVector2D(6.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.05;
    TestFalse(TEXT("累计鼠标位移 12px < 16px 仍不触发回切"), Tracker.ProcessEvent(SmallMouseMove));

    SmallMouseMove.MouseDelta = FVector2D(5.0, 0.0);
    SmallMouseMove.TimestampSeconds = 3.10;
    TestTrue(TEXT("累计鼠标位移 17px >= 16px 且超过冷却后切回 KeyboardMouse"), Tracker.ProcessEvent(SmallMouseMove));
    TestEqual(TEXT("切回键鼠后手柄家族重置为 None"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::None);

    FGameInputDeviceEvent PsButton;
    PsButton.EventType = EGameInputRawEventType::KeyDown;
    PsButton.SourceDevice = EGameInputDeviceType::Gamepad;
    PsButton.SourceGamepadFamily = EGameGamepadFamily::PlayStation;
    PsButton.TimestampSeconds = 4.0;
    TestTrue(TEXT("切换为 PlayStation 手柄"), Tracker.ProcessEvent(PsButton));

    FGameInputDeviceEvent GenericAxis;
    GenericAxis.EventType = EGameInputRawEventType::AnalogAxis;
    GenericAxis.SourceDevice = EGameInputDeviceType::Gamepad;
    GenericAxis.SourceGamepadFamily = EGameGamepadFamily::None;
    GenericAxis.AnalogAbsValue = 0.8f;
    GenericAxis.TimestampSeconds = 4.1;
    TestFalse(TEXT("通用手柄轴事件继承已有 PlayStation 家族，不引发冗余切换"), Tracker.ProcessEvent(GenericAxis));
    TestEqual(TEXT("家族仍保持 PlayStation"), Tracker.GetActiveGamepadFamily(), EGameGamepadFamily::PlayStation);

    TestTrue(
        TEXT("ForceSetDevice 直接注入 Switch 生效"),
        Tracker.ForceSetDevice(EGameInputDeviceType::Gamepad, EGameGamepadFamily::Switch, 5.0, TEXT("CommonUI"))
    );
    TestFalse(
        TEXT("注入相同状态不重复触发"),
        Tracker.ForceSetDevice(EGameInputDeviceType::Gamepad, EGameGamepadFamily::Switch, 5.1, TEXT("CommonUI"))
    );
    TestFalse(TEXT("ForceSetDevice 拒绝 Unknown"), Tracker.ForceSetDevice(EGameInputDeviceType::Unknown));
    TestEqual(TEXT("GetLastSwitchReason 返回 CommonUI"), Tracker.GetLastSwitchReason(), FName(TEXT("CommonUI")));
    TestEqual(TEXT("GetLastSwitchTimeSeconds 返回 5.0"), Tracker.GetLastSwitchTimeSeconds(), 5.0);

    FGameInputDeviceEvent NanMouse = SmallMouseMove;
    NanMouse.MouseDelta = FVector2D(std::numeric_limits<double>::quiet_NaN(), 0.0);
    TestFalse(TEXT("NaN 鼠标增量被安全忽略"), Tracker.ProcessEvent(NanMouse));

    FGameInputDeviceEvent ClassifiedEvent;
    TestFalse(TEXT("无效 FKey 分类返回 false"), FGameInputPreprocessor::ClassifyKeyDown(FKey(), 1.0, ClassifiedEvent));
    TestTrue(TEXT("键盘 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::W, 1.0, ClassifiedEvent));
    TestEqual(TEXT("W 识别为 KeyboardMouse"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::KeyboardMouse);
    TestTrue(TEXT("触控 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::TouchKeys[0], 1.0, ClassifiedEvent));
    TestEqual(TEXT("触控键识别为 Touch"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::Touch);
    TestTrue(TEXT("手柄 KeyDown 分类正确"), FGameInputPreprocessor::ClassifyKeyDown(EKeys::Gamepad_FaceButton_Bottom, 1.0, ClassifiedEvent));
    TestEqual(TEXT("手柄识别为 Gamepad"), ClassifiedEvent.SourceDevice, EGameInputDeviceType::Gamepad);
    TestFalse(TEXT("非手柄键 ClassifyAnalog 返回 false"), FGameInputPreprocessor::ClassifyAnalog(EKeys::W, 1.0f, 1.0, ClassifiedEvent));
    TestTrue(TEXT("手柄摇杆 ClassifyAnalog 返回 true"), FGameInputPreprocessor::ClassifyAnalog(EKeys::Gamepad_LeftX, -0.7f, 1.0, ClassifiedEvent));
    TestEqual(TEXT("AnalogAbsValue 取绝对值"), ClassifiedEvent.AnalogAbsValue, 0.7f);
    TestEqual(
        TEXT("鼠标移动 ClassifyPointerMove 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyPointerMove(FVector2D(10.0, 0.0), false, 1.0).SourceDevice,
        EGameInputDeviceType::KeyboardMouse
    );
    TestEqual(
        TEXT("触控移动 ClassifyPointerMove 识别为 Touch"),
        FGameInputPreprocessor::ClassifyPointerMove(FVector2D(10.0, 0.0), true, 1.0).SourceDevice,
        EGameInputDeviceType::Touch
    );
    TestEqual(
        TEXT("鼠标按下 ClassifyPointerDown 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyPointerDown(EKeys::LeftMouseButton, false, 1.0).SourceDevice,
        EGameInputDeviceType::KeyboardMouse
    );
    TestEqual(
        TEXT("触控按下 ClassifyPointerDown 识别为 Touch"),
        FGameInputPreprocessor::ClassifyPointerDown(EKeys::TouchKeys[0], true, 1.0).SourceDevice,
        EGameInputDeviceType::Touch
    );
    TestEqual(
        TEXT("滚轮 ClassifyMouseWheel 识别为 KeyboardMouse"),
        FGameInputPreprocessor::ClassifyMouseWheel(1.0).ReasonName,
        FName(TEXT("MouseWheel"))
    );
    TestEqual(
        TEXT("PS5 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("PS5_Cross"))),
        EGameGamepadFamily::PlayStation
    );
    TestEqual(
        TEXT("Switch 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("Switch_ProController_A"))),
        EGameGamepadFamily::Switch
    );
    TestEqual(
        TEXT("Xbox 手柄家族识别"),
        FGameInputPreprocessor::ResolveGamepadFamily(FKey(TEXT("Xbox_Menu"))),
        EGameGamepadFamily::Xbox
    );

    FInputDeviceTrackerConfig BadConfig;
    BadConfig.AnalogDeadZone = std::numeric_limits<float>::quiet_NaN();
    BadConfig.MouseMoveThresholdPx = -5.0f;
    BadConfig.SwitchCooldownSeconds = -1.0;
    Tracker.SetConfig(BadConfig);
    TestEqual(TEXT("非法死区回落默认 0.25"), Tracker.GetConfig().AnalogDeadZone, 0.25f);
    TestEqual(TEXT("负位移阈值钳位为 0"), Tracker.GetConfig().MouseMoveThresholdPx, 0.0f);
    TestEqual(TEXT("负冷却时间钳位为 0"), Tracker.GetConfig().SwitchCooldownSeconds, 0.0);

    Tracker.Reset();
    TestEqual(TEXT("Reset 后回到 Unknown"), Tracker.GetActiveDeviceType(), EGameInputDeviceType::Unknown);
    return true;
}

#endif
