#pragma once
namespace input
{
    class InputCapture
    {
    public:
        static bool key(int virtualKey, bool repeat);
        static bool motion(int x, int y);
        static bool blocksGame();
        static bool showsCursor();
    };
}
