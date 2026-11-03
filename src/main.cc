#include <iostream>

#include <snmalloc/snmalloc.h>

#include "ecs/entity.h"

int main() {
  ecs::EntityRegistry er = ecs::EntityRegistry();
  std::cerr << "test\n";
  std::cerr << er.New().GetId() << "\n";
  std::cerr << er.New().GetId() << "\n";
  std::cerr << er.New().GetId() << "\n";
  er.Free(ecs::Entity(1));
  std::cerr << er.New().GetId() << "\n";
  return 0;
}
