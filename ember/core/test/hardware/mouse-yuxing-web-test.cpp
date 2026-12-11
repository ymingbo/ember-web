// Web 1.3.3 行为回归：ROM 不保证每帧读鼠标，未发送位移必须保留。
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include "logic/hardware/mouse-yuxing/mouse-yuxing.hpp"
namespace {
using ember::logic::hardware::MouseYuxing;
void pulseWeb(MouseYuxing& m) { m.write(0); m.write(1); }
std::pair<int, int> packetWeb(MouseYuxing& m) {
  while (m.bitsLeft()) pulseWeb(m);
  std::array<unsigned, 3> b{};
  for (unsigned i=0; i<27; ++i) {
    pulseWeb(m);
    if (i%9>0 && i%9<8) b[i/9]=(b[i/9]<<1)|(m.read()^1);
  }
  return {static_cast<std::int8_t>(((b[0]&12)<<4)|(b[2]&63)),
          static_cast<std::int8_t>(((b[0]&3)<<6)|(b[1]&63))};
}
TEST(MouseYuxingWeb, AbsoluteMovementSurvivesFramesWithoutRomPolling) {
  MouseYuxing m;
  m.setPointer(0,0,0); m.syncFrame(); packetWeb(m);
  m.setPointer(120,80,0);
  for (int i=0;i<10;++i) m.syncFrame();
  int x=0,y=0;
  for (int i=0;i<4;++i) { auto d=packetWeb(m); x+=d.first; y+=d.second; }
  EXPECT_EQ(x,120); EXPECT_EQ(y,80);
  EXPECT_EQ(packetWeb(m),(std::pair<int,int>{0,0}));
}
TEST(MouseYuxingWeb, CapturedMovementSurvivesFramesWithoutRomPolling) {
  MouseYuxing m; m.setPacketMotion(true);
  for (int i=0;i<6;++i) { m.move(10,-4,0); m.syncFrame(); }
  for (int i=0;i<5;++i) m.syncFrame();
  int x=0,y=0;
  for (int i=0;i<3;++i) { auto d=packetWeb(m); x+=d.first; y+=d.second; }
  EXPECT_EQ(x,60); EXPECT_EQ(y,-24);
  EXPECT_EQ(packetWeb(m),(std::pair<int,int>{0,0}));
}
TEST(MouseYuxingWeb, MultiplePacketsConsumeMovementOnlyOnce) {
  MouseYuxing m; m.setPacketMotion(true); m.move(15,-10,0); m.syncFrame();
  EXPECT_EQ(packetWeb(m),(std::pair<int,int>{15,-10}));
  EXPECT_EQ(packetWeb(m),(std::pair<int,int>{0,0}));
}
TEST(MouseYuxingWeb, LargeCapturedMovementRetainsRemainder) {
  MouseYuxing m; m.setPacketMotion(true); m.move(240,-190,0); m.syncFrame();
  int x=0,y=0;
  for(int i=0;i<6;++i) {auto d=packetWeb(m); EXPECT_LE(std::abs(d.first),48); EXPECT_LE(std::abs(d.second),48); x+=d.first; y+=d.second;}
  EXPECT_EQ(x,240); EXPECT_EQ(y,-190);
}
}
