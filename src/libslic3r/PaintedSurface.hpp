#ifndef slic3r_PaintedSurface_hpp_
#define slic3r_PaintedSurface_hpp_

#include "TriangleMesh.hpp"

namespace Slic3r {
class FacetPaintRevision;
class FacetsAnnotation;
std::shared_ptr<const FacetPaintRevision> painted_surface_revision(const FacetsAnnotation &annotation, size_t originals);

// Build the flat-shaded render surfaces for a contiguous range of original
// triangle pages. The indices of the returned meshes are filament states.
std::vector<indexed_triangle_set> painted_surface_chunk(const TriangleMesh &mesh, const FacetPaintRevision &revision,
                                                         size_t first_page, size_t end_page);
}

#endif
