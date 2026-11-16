module;
#include <functional>
export module system;
export namespace ecs {
  template<typename ReturnType, typename ComponentData>
  class System {
  public:
    static System create() { return System(); };
  private:
    explicit System() {};
    std::function<ReturnType(ComponentData)> fn_;
  };

} // namespace ecs
