# dge

*dge* is a dumb game engine written in C++, combining a high-performance ECS with 
a Vulkan-based renderer. This project is my first real foray into C++ development.

## TODO:

- bind entity registry to a standalone thread
- create component template types as well as archetypes
  - each thread should run systems for a specific archetype, and any requests to
    create or free an entity should be done in an end-of-frame sync stage
- figure out how I'm going to glue systems to data
  - do systems purely act on local component data, or should they get access to 
    all component data for the entity?
  - are systems just function pointers or is there a better way?
