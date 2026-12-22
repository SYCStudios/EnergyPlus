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

// EnergyPlus Headers
#include <EnergyPlus/DataSurfaces.hh>
#include <EnergyPlus/SurfaceRayBVH.hh>

// C++ Headers
#include <limits>

namespace EnergyPlus {

void SurfaceRayBVH::build(EPVector<DataSurfaces::SurfaceData> const &surfaces, std::vector<int> const &candidates)
{
    clear();

    std::vector<Item> items;
    items.reserve(candidates.size());
    for (int const surfNum : candidates) {
        auto const &surface = surfaces(surfNum);
        auto const &plane = surface.plane;
        if (surface.Vertex.size() < 3 || (plane.x == 0.0 && plane.y == 0.0 && plane.z == 0.0)) {
            continue; // PierceSurface can never hit these
        }

        // PierceSurface accepts points on the surface's plane that are inside its 2D bounding box, so bound that region
        // rather than the vertices. They differ if the vertices are not quite coplanar.
        auto const &s2d = surface.surface2d;
        int const axis = s2d.axis; // Projection axis: the largest component of the plane normal, so never close to zero
        int const axis1 = (axis == 0) ? 1 : 0;
        int const axis2 = (axis == 2) ? 1 : 2;
        std::array<Real64, 3> const normal{plane.x, plane.y, plane.z};

        Item item;
        item.surfNum = surfNum;
        item.box.l[axis1] = s2d.vl.x;
        item.box.u[axis1] = s2d.vu.x;
        item.box.l[axis2] = s2d.vl.y;
        item.box.u[axis2] = s2d.vu.y;
        item.box.l[axis] = std::numeric_limits<Real64>::max();
        item.box.u[axis] = std::numeric_limits<Real64>::lowest();
        for (Real64 const a : {s2d.vl.x, s2d.vu.x}) {
            for (Real64 const b : {s2d.vl.y, s2d.vu.y}) {
                Real64 const c = -(normal[axis1] * a + normal[axis2] * b + plane.w) / normal[axis];
                item.box.l[axis] = std::min(item.box.l[axis], c);
                item.box.u[axis] = std::max(item.box.u[axis], c);
            }
        }

        // Pad by far more than the rounding error in PierceSurface's hit point
        for (int k = 0; k < 3; ++k) {
            Real64 const pad = 1.0e-6 * (1.0 + std::max(std::abs(item.box.l[k]), std::abs(item.box.u[k])));
            item.box.l[k] -= pad;
            item.box.u[k] += pad;
        }
        items.push_back(item);
    }

    if (!items.empty()) {
        surfNums.reserve(items.size());
        nodes.reserve(2 * items.size());
        buildNode(items, 0, (int)items.size());
    }
}

void SurfaceRayBVH::buildNode(std::vector<Item> &items, int const begin, int const end)
{
    int const nodeNum = (int)nodes.size();
    nodes.emplace_back();

    Box box = items[begin].box;
    for (int i = begin + 1; i < end; ++i) {
        for (int k = 0; k < 3; ++k) {
            box.l[k] = std::min(box.l[k], items[i].box.l[k]);
            box.u[k] = std::max(box.u[k], items[i].box.u[k]);
        }
    }
    nodes[nodeNum].box = box;

    if (end - begin <= maxLeafSize) {
        nodes[nodeNum].start = (int)surfNums.size();
        nodes[nodeNum].count = end - begin;
        for (int i = begin; i < end; ++i) {
            surfNums.push_back(items[i].surfNum);
        }
        return;
    }

    // Median split along the longest side
    int axis = 0;
    for (int k = 1; k < 3; ++k) {
        if (box.u[k] - box.l[k] > box.u[axis] - box.l[axis]) {
            axis = k;
        }
    }
    int const mid = begin + (end - begin) / 2;
    std::nth_element(items.begin() + begin, items.begin() + mid, items.begin() + end, [axis](Item const &a, Item const &b) {
        return a.box.l[axis] + a.box.u[axis] < b.box.l[axis] + b.box.u[axis];
    });

    buildNode(items, begin, mid);
    int const right = (int)nodes.size(); // nodes may have been reallocated, so index rather than hold a reference
    buildNode(items, mid, end);
    nodes[nodeNum].start = right;
}

} // namespace EnergyPlus
