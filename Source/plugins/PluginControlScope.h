#pragma once

// A native plug-in may dispatch messages while its synchronous host callers are on the stack.
class PluginControlScope final
{
public:
    PluginControlScope() noexcept { ++depth; }
    ~PluginControlScope() noexcept { --depth; }

    PluginControlScope (const PluginControlScope&) = delete;
    PluginControlScope& operator= (const PluginControlScope&) = delete;

    [[nodiscard]] static bool isActive() noexcept { return depth != 0; }

private:
    inline static thread_local unsigned depth = 0;
};
