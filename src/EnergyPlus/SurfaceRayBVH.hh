// EnergyPlus, Copyright (c) 1996-present, The Board of Trustees of the University of Illinois,
// The Regents of the University of California, through Lawrence Berkeley National Laboratory
// (subject to receipt of any required approvals from the U.S. Dept. of Energy), Oak Ridge
// National Laboratory, managed by UT-Battelle, Alliance for Energy Innovation, LLC, and other
// contributors. All rights reserved.
//
// NOTICE: This Software was developed under funding from the U.S. Department of Energy and the
// U.S. Government consequently retains certain rights. As such, the U.S. Government has been
// granted for itself and others acting on its behalf a paid-up, nonexclusive, irrevocable,
// worldwide license in the Software to reproduce, distribute copies to the public, prepare
// derivative works, and perform publicly and display publicly, and to permit others to do so.
//
// Redistribution and use in source and binary forms, with or without modification, are permitted
// provided that the following conditions are met:
//
// (1) Redistributions of source code must retain the above copyright notice, this list of
//     conditions and the following disclaimer.
//
// (2) Redistributions in binary form must reproduce the above copyright notice, this list of
//     conditions and the following disclaimer in the documentation and/or other materials
//     provided with the distribution.
//
// (3) Neither the name of the University of California, Lawrence Berkeley National Laboratory,
//     the University of Illinois, U.S. Dept. of Energy nor the names of its contributors may be
//     used to endorse or promote products derived from this software without specific prior
//     written permission.
//
// (4) Use of EnergyPlus(TM) Name. If Licensee (i) distributes the software in stand-alone form
//     without changes from the version obtained under this License, or (ii) Licensee makes a
//     reference solely to the software portion of its product, Licensee must refer to the
//     software as "EnergyPlus version X" software, where "X" is the version number Licensee
//     obtained under this License and may not use a different name for the software. Except as
//     specifically required in this Section (4), Licensee shall not use in a company name, a
//     product name, in advertising, publicity, or other promotional activities any name, trade
//     name, trademark, logo, or other designation of "EnergyPlus", "E+", "e+" or confusingly
//     similar designation, without the U.S. Department of Energy's prior written consent.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR
// IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY
// AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
// CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
// THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
// OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.

#ifndef SurfaceRayBVH_hh_INCLUDED
#define SurfaceRayBVH_hh_INCLUDED

// EnergyPlus Headers
#include <EnergyPlus/EPVector.hh>
#include <EnergyPlus/EnergyPlus.hh>
#include <EnergyPlus/Geometry/Vector3D.hh>

// C++ Headers
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace EnergyPlus {

// Forward
namespace DataSurfaces {
    struct SurfaceData;
}

// Bounding volume hierarchy over surfaces for "does this ray hit anything?" queries.
//
// This only culls: the caller's predicate decides whether a candidate surface is really hit (normally with
// PierceSurface). Boxes are conservative with respect to PierceSurface, so a query gives exactly the same answer
// as testing every surface. Unlike SurfaceOctree it holds surface indices, not pointers, and does not drop
// transparent surfaces.
class SurfaceRayBVH
{
public:
    // Build over the given surface numbers. SurfaceData::set_computed_geometry must have been called for them.
    void build(EPVector<DataSurfaces::SurfaceData> const &surfaces, std::vector<int> const &candidates);

    void clear()
    {
        nodes.clear();
        surfNums.clear();
    }

    // True if predicate(surfNum) is true for any surface whose box is touched by the ray. Order of testing is unspecified.
    template <typename Predicate> bool anyHit(Vector3D const &origin, Vector3D const &dir, Predicate const &predicate) const
    {
        if (nodes.empty()) {
            return false;
        }
        std::array<Real64, 3> const o{origin.x, origin.y, origin.z};
        std::array<Real64, 3> const inv{safeInverse(dir.x), safeInverse(dir.y), safeInverse(dir.z)};
        std::array<int, maxDepth + 1> stack;
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            int const nodeNum = stack[--top];
            Node const &node = nodes[nodeNum];
            if (!node.box.hitBy(o, inv)) {
                continue;
            }
            if (node.count > 0) { // Leaf
                for (int i = node.start; i < node.start + node.count; ++i) {
                    if (predicate(surfNums[i])) {
                        return true;
                    }
                }
            } else {
                stack[top++] = node.start;  // Right child
                stack[top++] = nodeNum + 1; // Left child directly follows its parent
            }
        }
        return false;
    }

private:
    static constexpr int maxLeafSize = 4;
    static constexpr int maxDepth = 64; // Median splits halve each node, so real depth is about log2(number of surfaces)

    struct Box
    {
        std::array<Real64, 3> l;
        std::array<Real64, 3> u;

        bool hitBy(std::array<Real64, 3> const &o, std::array<Real64, 3> const &inv) const
        {
            Real64 tMin = 0.0;
            Real64 tMax = 1.0e300;
            for (int k = 0; k < 3; ++k) {
                Real64 const t1 = (l[k] - o[k]) * inv[k];
                Real64 const t2 = (u[k] - o[k]) * inv[k];
                tMin = std::max(tMin, std::min(t1, t2));
                tMax = std::min(tMax, std::max(t1, t2));
            }
            return tMin <= tMax;
        }
    };

    struct Node
    {
        Box box;
        int start = 0; // Leaf: first entry in surfNums. Branch: index of right child.
        int count = 0; // Leaf: number of surfaces. Branch: 0.
    };

    struct Item
    {
        int surfNum;
        Box box;
    };

    std::vector<Node> nodes;
    std::vector<int> surfNums;

    static Real64 safeInverse(Real64 const v)
    {
        // A large finite value (not infinity) avoids 0 * inf = NaN when the origin lies on a box face
        // Choosing the divisor first keeps MSVC from warning (C4723) when it can see that v is 0
        return 1.0 / (std::abs(v) > 1.0e-100 ? v : 1.0e-100);
    }

    void buildNode(std::vector<Item> &items, int begin, int end);
};

} // namespace EnergyPlus

#endif
