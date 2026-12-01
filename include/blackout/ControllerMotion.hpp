#pragma once
#include <cstdint>

namespace blackout
{
    enum class PadSensor
    {
        AngularVelocity,
        Acceleration
    };
    enum class AuxiliaryButton
    {
        None,
        Touchpad,
        Misc,
        RightPaddle1,
        LeftPaddle1,
        RightPaddle2,
        LeftPaddle2
    };
    // SDL device coordinates, radians per second or metres per second squared.
    struct SensorReading
    {
        float X{}, Y{}, Z{};
    };
    struct ControllerSensors
    {
        bool (*Requested)();
        void (*Receive)(std::uint32_t device, PadSensor sensor, SensorReading sample, std::uint64_t nanoseconds);
        void (*Button)(std::uint32_t device, AuxiliaryButton button, bool pressed);
        void (*Disconnect)(std::uint32_t device);
        bool requested() const
        {
            return Requested();
        }
        void receive(std::uint32_t device, PadSensor sensor, SensorReading sample, std::uint64_t ns) const
        {
            Receive(device, sensor, sample, ns);
        }
        void button(std::uint32_t device, AuxiliaryButton button, bool down) const
        {
            Button(device, button, down);
        }
        void disconnect(std::uint32_t device) const
        {
            Disconnect(device);
        }
    };
    inline constexpr char ControllerSensorsService[] = "input.controller.sensors.1";
    // Degrees accumulated since the last gameplay look update, left and down positive.
    struct CameraTurn
    {
        float Yaw{}, Pitch{};
        bool Recenter{};
    };
    struct CameraMotion
    {
        CameraTurn (*Take)(std::uint64_t monotonicNS);
        CameraTurn take(std::uint64_t ns) const
        {
            return Take(ns);
        }
    };
    inline constexpr char CameraMotionService[] = "input.camera.motion.1";
}
