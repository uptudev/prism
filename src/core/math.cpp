module;
#include <cmath>
export module math;
import aliases;
export namespace core {
  namespace math {

    inline usize fold_signed_to_unsigned(int val) {
      if (val >= 0) {
        return static_cast<usize>(val * 2);
      } else {
        return static_cast<usize>((-val * 2) - 1);
      }
    }

    inline usize compute_spatial_key(float x, float y, float z, float cell_size) {
      int cell_x = static_cast<int>(std::floor(x / cell_size));
      int cell_y = static_cast<int>(std::floor(y / cell_size));
      int cell_z = static_cast<int>(std::floor(z / cell_size));

      usize mem_cell_x = fold_signed_to_unsigned(cell_x);
      usize mem_cell_y = fold_signed_to_unsigned(cell_y);
      usize mem_cell_z = fold_signed_to_unsigned(cell_z);

      // only 2048 spatial cells can be loaded at a tims
      // TODO: use some form of LOD to centre this calculation
      // around the player

      return mem_cell_x | (mem_cell_y << 11) | (mem_cell_z << 22);
    }

  };
};
