#include <iostream>

#include <snmalloc/snmalloc.h>

#include "ecs/entity.h"
#include "debug/print.h"

int main() {
  ecs::EntityRegistry er;
  debug::EPrintLn(er.New().id());
  debug::EPrintLn(er.New().id());
  debug::EPrintLn(er.New().id());
  er.Free(ecs::Entity(0));
  debug::EPrintLn(er.New().id());
  er.Free(ecs::Entity(1));
  debug::EPrintLn(er.New().id());
  debug::EPrintLn(er.New().id());
  debug::EPrintLn(er.New().id());
  return 0;
}
