/*
 * ------------------------------------------------------------------------
 * 名称：scheduler-state.hpp
 * 说明：硬件契约：存档与读档时保存、恢复一个调度器事件的辅助函数。
 * 作者：sungbin
 * 邮箱：sungbin@3578.cn
 * 日期：2026-12-08
 * 备注：部件持有的事件编号写成“编号、时间点、标记”，读档时按原编号重新登记，
 *       这样同一时间点的事件仍按原来的先后触发；调度器本身的时钟与下一个编号由主机先恢复。
 * ------------------------------------------------------------------------
 */

#pragma once

#include "contracts/hardware/scheduler.hpp"
#include "contracts/hardware/state-stream.hpp"

namespace ember::contracts::hardware {

/** 保存一个事件：没有这个事件或已经触发时只写“没有”。 */
inline void saveEvent(StateWriter& out, const Scheduler& scheduler, EventId id) {
  const auto event = id == NO_EVENT ? std::nullopt : scheduler.pending(id);
  out.boolean(event.has_value());
  if (!event.has_value()) return;
  out.u64(id);
  out.i64(event->when);
  out.u32(event->tag);
}

/**
 * 读回一个事件并按原编号登记。
 * @return 登记的事件编号；保存时没有事件则返回 NO_EVENT。
 */
inline EventId loadEvent(StateReader& in, Scheduler& scheduler, EventListener& listener) {
  if (!in.boolean()) return NO_EVENT;
  const EventId id = in.u64();
  const MasterTime when = in.i64();
  const std::uint32_t tag = in.u32();
  scheduler.restoreEvent(id, when, listener, tag);
  return id;
}

}  // namespace ember::contracts::hardware
