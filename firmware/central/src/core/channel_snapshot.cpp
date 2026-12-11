#include "channel_snapshot.h"

#include <string.h>

namespace ysens {

void describeChannel(ChanId id, const SensorConfig& c, const ChannelConfig& cc, const ChannelLabels* labels,
                     bool v1Ina, bool internalAdc, ysync::ChannelEntry& e) {
  e = ysync::ChannelEntry();
  uint32_t bit = chBit(id);
  e.id = chanName(id);
  e.type = chanType(id);
  e.src = chanSrc(id, c, v1Ina);
  e.decimals = chanDecimals(id);
  e.prio = cc.prioOn(id);
  e.show = !(cc.hide & bit);
  e.hasLo = e.type != 'w' && (cc.hasLo & bit);
  e.hasHi = e.type != 'w' && (cc.hasHi & bit);
  if (e.type == 'v') {
    const VoltChannel& v = cc.voltOf(chanSlot(id, c, v1Ina), c);
    e.lo = v.lowMv;
    e.hi = v.highMv;
  } else if (id >= CH_T1 && id <= CH_T8) {
    e.lo = cc.tempLow((uint8_t)(id - CH_T1), c) * 100;
    e.hi = cc.tempHigh((uint8_t)(id - CH_T1), c) * 100;
  } else if (id == CH_SHT_T) {
    e.lo = cc.shtLowC10 * 100;
    e.hi = cc.shtHighC10 * 100;
  } else if (id == CH_SHT_H) {
    e.lo = cc.rhLow * 1000;
    e.hi = cc.rhHigh * 1000;
  } else if (e.type == 'i') {
    CurId k = chanCur(id);
    e.lo = cc.cur[k].loMa;
    e.hi = cc.cur[k].hiMa;
    if (chanIna(id)) e.shuntUohm = cc.inaCal(chanInaN(id), c).shuntUohm;
    e.onMa = internalAdc ? c.pumpOnMaInt : cc.pump[k].onMa;
    e.offMa = internalAdc ? c.pumpOffMaInt : cc.pump[k].offMa;
  }
  if (labels) {
    memcpy(e.name, labels->name[id], sizeof(e.name));
    e.name[sizeof(e.name) - 1] = 0;
    e.words = labels->words[id];
  }
}

}  // namespace ysens
