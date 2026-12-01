#pragma once
namespace blackout
{
    // Register under InputCapturePrefix followed by the module ID. Key and Motion
    // consume an event by returning true. Keyboard rebinding takes precedence.
    struct InputCapture
    {
        bool (*Key)(int virtualKey, bool repeated);
        bool (*Motion)(int relativeX, int relativeY);
        bool (*BlocksGame)();
        bool (*ShowsCursor)();
    };
    inline constexpr char InputCapturePrefix[] = "input.capture.";
}
