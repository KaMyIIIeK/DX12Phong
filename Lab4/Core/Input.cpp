#include "Input.h"

void Input::Reset()
{
    m_keys.fill(false);
}

void Input::SetKeyDown(WPARAM key, bool down)
{
    if (key < m_keys.size())
        m_keys[static_cast<size_t>(key)] = down;
}

bool Input::IsKeyDown(int key) const
{
    return key >= 0 && key < static_cast<int>(m_keys.size()) && m_keys[static_cast<size_t>(key)];
}
