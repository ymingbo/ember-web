/*
 * ------------------------------------------------------------------------
 * 名称：speed-resampler.hpp
 * 说明：调速时的声音重采样：把主机每帧生成的采样压缩或拉长，让声音随速度加快或放慢。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-14
 * 备注：速度为 200% 时每两个输入采样得出一个输出采样，音调随之升高一倍；
 *       输出采样是它所占输入区间的平均值，压缩时不产生混叠。
 *       余下的不足一个输出采样的部分留到下一次调用，帧与帧之间没有间断。只在模拟线程使用。
 * ------------------------------------------------------------------------
 */

#pragma once

#include <span>
#include <vector>

namespace ember::logic::runtime {

/** 按速度重采样单声道采样。 */
class SpeedResampler {
 public:
  /** 丢掉没凑够一个输出采样的余量；换速度、重新开始播放时调用。 */
  void reset();

  /**
   * 重采样一段采样。
   * @param input 主机这一帧生成的采样。
   * @param percent 速度百分比，大于 0；100 时输出与输入相同。
   * @param output 先被清空，再放入得到的采样。
   */
  void process(std::span<const float> input, unsigned percent, std::vector<float>& output);

 private:
  /** 当前输出采样已累计的输入加权和与所占的输入长度（以输入采样计）。 */
  double sum_{0.0};
  double length_{0.0};
};

}  // namespace ember::logic::runtime
