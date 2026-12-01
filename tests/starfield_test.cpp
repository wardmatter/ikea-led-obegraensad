#include "starfield.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <algorithm>
using namespace lamp;
static unsigned pixels(const Frame &f) {
  unsigned count = 0;
  for (auto level : f.pixels) if (level) ++count;
  return count;
}
int main(int argc, char **) {
  static_assert(sizeof(Starfield) < 2048);
  Starfield silence(42);
  silence.beat(1000); assert(silence.count() == 0);
  silence.sample(1000, 0); assert(silence.count() == 0);
  // Sustained quiet music stays visible even without any peak/beat events.
  Starfield sustained(43);
  for (uint32_t t = 1000; t < 12000; t += 50) {
    sustained.sample(t, 2000);
    Frame visible; sustained.draw(visible, t);
    assert(pixels(visible) > 0 && sustained.count() <= Starfield::CAPACITY);
  }
  // Silence and stalled samples create no new dots; existing dots fade out.
  sustained.sample(12000, 0);
  Frame stopped; sustained.draw(stopped, 16000); assert(pixels(stopped) == 0);
  sustained.sample(17000, 2000);
  Frame stalled; sustained.draw(stalled, 21000); assert(pixels(stalled) == 0);
  Starfield quiet(42), loud(42);
  quiet.setLoudness(16000); loud.setLoudness(60000);
  quiet.beat(1000); loud.beat(1000);
  assert(loud.count() == 15); // Original first burst was three dots.
  Frame a,b; quiet.draw(a,1000); loud.draw(b,1000);
  assert(quiet.count() == loud.count() && pixels(a) == quiet.count());
  for (unsigned i = 0; i < 256; ++i) if (a.pixels[i]) assert(b.pixels[i] > a.pixels[i]);
  unsigned before = loud.count(); loud.beat(1050); assert(loud.count() == before);
  Frame faded; loud.draw(faded,1600);
  assert(pixels(faded) == pixels(b));
  for (unsigned i = 0; i < 256; ++i) if (b.pixels[i])
    assert(faded.pixels[i] > 0 && faded.pixels[i] < b.pixels[i]);
  Frame expired; loud.draw(expired,5000); assert(loud.count() == 0);
  Starfield slow(42), fast(42); slow.setLoudness(50000); fast.setLoudness(50000);
  unsigned slowTotal=0, fastTotal=0;
  for (uint32_t t=1000; t<12000; t+=250) {
    if (t%1000==0) slow.beat(t);
    fast.beat(t);
    Frame s,f; slow.draw(s,t); fast.draw(f,t);
    assert(pixels(s) == slow.count() && pixels(f) == fast.count());
    assert(fast.count() <= Starfield::CAPACITY);
    slowTotal += slow.count(); fastTotal += fast.count();
  }
  assert(fastTotal > slowTotal * 2);
  assert(fast.beatInterval() < slow.beatInterval());
  fast.clear(); assert(fast.count() == 0);
  // Random expirations remove individuals rather than clearing a whole burst.
  Starfield random(55); random.setLoudness(50000); random.beat(1000,true);
  unsigned previous=random.count(); bool partial=false;
  for (uint32_t t=1100;t<=5000;t+=100) {
    Frame f; random.draw(f,t);
    if (random.count() < previous && random.count()>0) partial=true;
    previous=random.count();
  }
  assert(partial && random.count() == 0);
  Starfield wrap(42); wrap.setLoudness(50000); wrap.beat(UINT32_MAX-500);
  Frame f; wrap.draw(f,4000); assert(wrap.count()==0);
  if (argc > 1) {
    Starfield preview(42); uint32_t next=0;
    for (unsigned frame=0; frame<160; ++frame) {
      uint32_t now=frame*50;
      preview.setLoudness(frame<100 ? 20000 : 60000);
      if (now>=next) { preview.beat(now,frame%4==0); next=now+(frame<50?1000:333); }
      Frame image; preview.draw(image,now);
      char name[100]; std::snprintf(name,sizeof(name),"/tmp/obegraensad-star-%03u.pgm",frame);
      std::ofstream out(name); out<<"P2\n16 16\n255\n";
      for(auto level:image.pixels) out<<unsigned(level)<<' ';
    }
  }
  std::printf("Starfield tests passed: faster rhythm produced %.1fx the sampled stars\n",double(fastTotal)/slowTotal);
}
