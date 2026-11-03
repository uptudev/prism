#include <iostream>

#include <snmalloc/snmalloc.h>

#include "ecs/entity.h"
#include "debug/print.h"

int main() {
  ecs::EntityRegistry er;
  debug::EPrintLn(er.New().GetId());
  debug::EPrintLn(er.New().GetId());
  debug::EPrintLn(er.New().GetId());
  er.Free(ecs::Entity(0));
  debug::EPrintLn(er.New().GetId());
  er.Free(ecs::Entity(1));
  debug::EPrintLn(er.New().GetId());
  debug::EPrintLn(er.New().GetId());
  debug::EPrintLn(er.New().GetId());
  return 0;
}
