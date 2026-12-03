#include "DesktopIntegration.h"
namespace
{
class NullDesktop final : public DesktopBackend
{
    bool install (int, DesktopShortcut) override { return false; }
    void remove (int) override {}
    void refresh() override {}
};
}
std::unique_ptr<DesktopBackend> makeDesktopBackend (DesktopIntegration&) { return std::make_unique<NullDesktop>(); }
