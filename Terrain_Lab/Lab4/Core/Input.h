#pragma once
#include <array>
#include <windows.h>

class Input
{
public:
    void Reset();
    void SetKeyDown(WPARAM key, bool down);
    bool IsKeyDown(int key) const;

private:
    std::array<bool, 256> m_keys{};
};
