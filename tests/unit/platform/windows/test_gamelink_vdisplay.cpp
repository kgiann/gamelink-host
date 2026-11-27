/**
 * @file tests/unit/platform/windows/test_gamelink_vdisplay.cpp
 * @brief Tests for the Windows GameLink virtual display backend helpers that do not need the driver.
 */

// test includes
#include "../../../tests_common.h"

#ifdef _WIN32
  // local includes
  #include <src/gamelink/virtual_display.h>
  #include <src/platform/windows/gamelink_vdisplay.h>
  #include <src/platform/windows/gamelink_vdisplay_driver.h>

using namespace std::literals;
namespace vdw = gamelink::vdisplay::windows;

TEST(WindowsGameLinkVirtualDisplayTest, AcceptsTheSudoVdaProtocolItWasWrittenFor) {
  EXPECT_TRUE(vdw::protocol_compatible(0, 2));
  EXPECT_TRUE(vdw::protocol_compatible(0, 3));
  EXPECT_FALSE(vdw::protocol_compatible(0, 1));
  EXPECT_FALSE(vdw::protocol_compatible(1, 2));
}

TEST(WindowsGameLinkVirtualDisplayTest, PingsThreeTimesPerWatchdogPeriod) {
  EXPECT_EQ(vdw::ping_interval(3), 1000ms);
  EXPECT_EQ(vdw::ping_interval(10), 3333ms);
  EXPECT_EQ(vdw::ping_interval(0), std::nullopt);
}

TEST(WindowsGameLinkVirtualDisplayTest, FindsTheGameLinkDisplayByItsMonitorName) {
  const display_device::EnumeratedDeviceList devices {
    {.m_device_id = "{dell}", .m_friendly_name = "DELL U4025QW"},
    {.m_device_id = "{gamelink}", .m_friendly_name = "GameLink"},
  };
  EXPECT_EQ(vdw::find_device_id(devices), "{gamelink}");
  EXPECT_EQ(vdw::find_device_id({{.m_device_id = "{dell}", .m_friendly_name = "DELL U4025QW"}}), std::nullopt);
  EXPECT_EQ(vdw::find_device_id({{.m_device_id = "", .m_friendly_name = "GameLink"}}), std::nullopt);
  EXPECT_EQ(vdw::find_device_id({}), std::nullopt);
}

TEST(WindowsGameLinkVirtualDisplayTest, PlatformBackendIsTheSudoVdaBackend) {
  auto backend = gamelink::vdisplay::make_platform_backend();
  ASSERT_NE(backend, nullptr);
  EXPECT_EQ(dynamic_cast<gamelink::vdisplay::null_backend_t *>(backend.get()), nullptr);
}

TEST(WindowsGameLinkVirtualDisplayTest, InactiveTargetsHaveNoGdiName) {
  EXPECT_TRUE(gamelink::vdisplay::sudovda::gdi_name({{0xffffffff, 0x7fffffff}, 0xffffffff}).empty());
}
#endif
