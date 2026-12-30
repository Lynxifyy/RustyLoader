//! Greedy meshing with face culling and per-vertex ambient occlusion.
//!
//! The mesher turns a chunk's block array into a vertex/index buffer the render bridge can upload
//! directly. Three properties keep the vertex count (and so the upload and the draw) small:
//!
//! * **Face culling.** A face is emitted only when the neighbour across it is transparent, so the
//!   interior of a solid mass contributes nothing.
//! * **Greedy merging.** Coplanar faces of the same block are merged into the largest possible
//!   rectangle, which is what turns a flat field into a handful of quads instead of thousands.
//! * **Ambient occlusion.** Each face corner is darkened by how many of its three neighbours on the
//!   air side are solid. The four corner levels are packed into the merge key, so a greedy merge
//!   never swallows a shaded cell, and the quad diagonal is flipped to keep the interpolation even.
//!
//! The output is deliberately a plain `Vec<f32>`/`Vec<u32>`: the seam to the game is "here are
//! floats", not a Rust type the C++ side would have to mirror.

use crate::chunk::{is_transparent, Chunk, CHUNK_SIZE};

/// One vertex: position, normal, texture coordinate, ambient occlusion, block id.
///
/// 8 floats per vertex. Laid out flat so the whole buffer is one upload.
pub const FLOATS_PER_VERTEX: usize = 8;

/// A meshed chunk: interleaved vertices and indices.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Mesh {
    pub vertices: Vec<f32>,
    pub indices: Vec<u32>,
}

impl Mesh {
    pub fn vertex_count(&self) -> usize {
        self.vertices.len() / FLOATS_PER_VERTEX
    }

    pub fn triangle_count(&self) -> usize {
        self.indices.len() / 3
    }

    pub fn is_empty(&self) -> bool {
        self.indices.is_empty()
    }
}

/// Compact ambient-occlusion level for one face corner (0 = occluded, 3 = fully open).
#[inline]
fn occlusion_level(side1: bool, side2: bool, corner: bool) -> u8 {
    if side1 && side2 {
        return 0;
    }
    3 - (side1 as u8 + side2 as u8 + corner as u8)
}

#[inline]
fn occlusion_factor(level: u8) -> f32 {
    match level {
        0 => 0.0,
        1 => 0.5,
        2 => 0.75,
        _ => 1.0,
    }
}

/// Mask cell encoding block id and packed 4-corner AO levels (2 bits per corner).
/// Keeping AO in the merge key prevents greedy merging from erasing interior shading.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct FaceCell {
    block: u8,
    ao_packed: u8,
}

#[inline]
fn is_solid_at<F: FnMut(i32, i32, i32) -> bool>(
    chunk: &Chunk,
    x: i32,
    y: i32,
    z: i32,
    neighbour_solid: &mut F,
) -> bool {
    if (0..CHUNK_SIZE).contains(&x)
        && (0..chunk.height).contains(&y)
        && (0..CHUNK_SIZE).contains(&z)
    {
        chunk.is_solid(x, y, z)
    } else {
        neighbour_solid(x, y, z)
    }
}

/// Computes the 4 corner AO levels on the air-side plane (`slice + sign`) of voxel `(slice, u, v)`.
#[allow(clippy::too_many_arguments)]
fn compute_face_ao<F: FnMut(i32, i32, i32) -> bool>(
    chunk: &Chunk,
    axis: usize,
    u_axis: usize,
    v_axis: usize,
    air_slice: i32,
    u: i32,
    v: i32,
    neighbour_solid: &mut F,
) -> u8 {
    const CORNERS: [(i32, i32); 4] = [(-1, -1), (1, -1), (1, 1), (-1, 1)];
    let mut packed = 0u8;
    for (i, (du, dv)) in CORNERS.iter().enumerate() {
        let (s1x, s1y, s1z) = place(axis, u_axis, v_axis, air_slice, u + du, v);
        let (s2x, s2y, s2z) = place(axis, u_axis, v_axis, air_slice, u, v + dv);
        let (cx, cy, cz) = place(axis, u_axis, v_axis, air_slice, u + du, v + dv);
        let s1 = is_solid_at(chunk, s1x, s1y, s1z, neighbour_solid);
        let s2 = is_solid_at(chunk, s2x, s2y, s2z, neighbour_solid);
        let c = is_solid_at(chunk, cx, cy, cz, neighbour_solid);
        packed |= occlusion_level(s1, s2, c) << (i * 2);
    }
    packed
}

/// Meshes a chunk.
///
/// `neighbour_solid` answers whether a block in a neighbouring chunk is solid; a caller that has
/// only the one chunk passes a closure returning false, and the chunk's outer faces are drawn
/// (correct, just not merged across the boundary).
pub fn mesh<F>(chunk: &Chunk, mut neighbour_solid: F) -> Mesh
where
    F: FnMut(i32, i32, i32) -> bool,
{
    let mut mesh = Mesh::default();
    // The largest slice is 16 x max(height, 16): the X and Z sweeps are height x 16, the Y sweep
    // is 16 x 16, so a height below 16 still needs 256 cells.
    let max_mask = (chunk.height.max(CHUNK_SIZE) * CHUNK_SIZE) as usize;
    let mut mask = vec![None::<FaceCell>; max_mask];

    // Sweep each axis in both directions (+1 and -1) independently so single-block-thick
    // walls, floors, overhangs, and floating islands never lose their opposite face.
    for axis in 0..3usize {
        let (u_axis, v_axis) = match axis {
            0 => (1, 2),
            1 => (0, 2),
            _ => (0, 1),
        };
        let size_axis = [CHUNK_SIZE, chunk.height, CHUNK_SIZE][axis];
        let size_u = [CHUNK_SIZE, chunk.height, CHUNK_SIZE][u_axis];
        let size_v = [CHUNK_SIZE, chunk.height, CHUNK_SIZE][v_axis];

        for slice in 0..size_axis {
            for sign in [1i32, -1i32] {
                let mut any_visible = false;
                let air_slice = slice + sign;
                for v in 0..size_v {
                    for u in 0..size_u {
                        let cell_idx = (u + size_u * v) as usize;
                        let (x, y, z) = place(axis, u_axis, v_axis, slice, u, v);
                        let block = chunk.block(x, y, z);
                        if is_transparent(block) {
                            mask[cell_idx] = None;
                            continue;
                        }
                        let (nx, ny, nz) = place(axis, u_axis, v_axis, air_slice, u, v);
                        let neighbor_opaque = if in_chunk(axis, air_slice, size_axis) {
                            !is_transparent(chunk.block(nx, ny, nz))
                        } else {
                            neighbour_solid(nx, ny, nz)
                        };
                        if !neighbor_opaque {
                            let ao_packed = compute_face_ao(
                                chunk,
                                axis,
                                u_axis,
                                v_axis,
                                air_slice,
                                u,
                                v,
                                &mut neighbour_solid,
                            );
                            mask[cell_idx] = Some(FaceCell { block, ao_packed });
                            any_visible = true;
                        } else {
                            mask[cell_idx] = None;
                        }
                    }
                }
                if !any_visible {
                    continue;
                }

                // Greedy-merge cells that share both block id and packed corner AO.
                for v in 0..size_v {
                    let mut u = 0;
                    while u < size_u {
                        let Some(cell) = mask[(u + size_u * v) as usize] else {
                            u += 1;
                            continue;
                        };
                        let mut width = 1;
                        while u + width < size_u
                            && mask[(u + width + size_u * v) as usize] == Some(cell)
                        {
                            width += 1;
                        }
                        let mut height = 1;
                        'outer: while v + height < size_v {
                            for du in 0..width {
                                if mask[(u + du + size_u * (v + height)) as usize] != Some(cell) {
                                    break 'outer;
                                }
                            }
                            height += 1;
                        }
                        emit_quad(
                            &mut mesh, axis, u_axis, v_axis, slice, u, v, width, height, sign, cell,
                        );
                        for dv in 0..height {
                            for du in 0..width {
                                mask[(u + du + size_u * (v + dv)) as usize] = None;
                            }
                        }
                        u += width;
                    }
                }
            }
        }
    }
    mesh
}

fn in_chunk(axis: usize, slice: i32, size: i32) -> bool {
    let _ = axis;
    slice >= 0 && slice < size
}

/// Maps a (slice, u, v) coordinate on `axis` back to a (x, y, z) block coordinate.
fn place(axis: usize, u_axis: usize, v_axis: usize, slice: i32, u: i32, v: i32) -> (i32, i32, i32) {
    let mut coord = [0i32; 3];
    coord[axis] = slice;
    coord[u_axis] = u;
    coord[v_axis] = v;
    (coord[0], coord[1], coord[2])
}

#[allow(clippy::too_many_arguments)]
fn emit_quad(
    mesh: &mut Mesh,
    axis: usize,
    u_axis: usize,
    v_axis: usize,
    slice: i32,
    u: i32,
    v: i32,
    width: i32,
    height: i32,
    sign: i32,
    cell: FaceCell,
) {
    let base = mesh.vertex_count() as u32;
    let plane = slice + if sign > 0 { 1 } else { 0 };
    let mut normal = [0.0f32; 3];
    normal[axis] = sign as f32;

    let corner_uv = [(0, 0), (width, 0), (width, height), (0, height)];
    let order: [usize; 4] = if sign > 0 { [0, 1, 2, 3] } else { [3, 2, 1, 0] };
    let mut aos = [0u8; 4];

    for (dst, &src) in order.iter().enumerate() {
        let (cu, cv) = corner_uv[src];
        let (x, y, z) = place(axis, u_axis, v_axis, plane, u + cu, v + cv);
        let ao_level = (cell.ao_packed >> (src * 2)) & 0x3;
        aos[dst] = ao_level;
        mesh.vertices.extend_from_slice(&[
            x as f32,
            y as f32,
            z as f32,
            normal[0],
            normal[1],
            normal[2],
            occlusion_factor(ao_level),
            cell.block as f32,
        ]);
    }
    // Flip quad diagonal to reduce ambient-occlusion interpolation anisotropy.
    if aos[0] + aos[2] > aos[1] + aos[3] {
        mesh.indices
            .extend_from_slice(&[base, base + 1, base + 2, base, base + 2, base + 3]);
    } else {
        mesh.indices
            .extend_from_slice(&[base + 1, base + 2, base + 3, base + 1, base + 3, base]);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::chunk::{generate_chunk, ChunkPos, TerrainConfig, AIR, STONE};

    fn empty_chunk(height: i32) -> Chunk {
        Chunk {
            pos: ChunkPos { x: 0, z: 0 },
            height,
            blocks: vec![AIR; (CHUNK_SIZE * CHUNK_SIZE * height) as usize],
            heightmap: vec![0; (CHUNK_SIZE * CHUNK_SIZE) as usize],
            biome: "plains".to_string(),
        }
    }

    fn put(chunk: &mut Chunk, x: i32, y: i32, z: i32, block: u8) {
        let index = chunk.index(x, y, z).expect("in range");
        chunk.blocks[index] = block;
    }

    fn flat_chunk() -> Chunk {
        let config = TerrainConfig {
            seed: 1,
            base_height: 32,
            amplitude: 0,
            sea_level: 0,
            height: 64,
            octaves: 1,
            warp: 0.0,
            default_biome: "plains".to_string(),
        };
        generate_chunk(
            &config,
            &crate::biome::BiomeRegistry::new("plains"),
            ChunkPos { x: 0, z: 0 },
        )
    }

    #[test]
    fn a_flat_chunk_meshes_and_merges() {
        let chunk = flat_chunk();
        let mesh = mesh(&chunk, |_, _, _| false);
        assert!(!mesh.is_empty());
        // The top of a flat chunk is one merged quad per face direction set, not 256 quads.
        let top_vertices = 4;
        assert!(
            mesh.vertex_count() < 256 * 4,
            "greedy merging should cut the vertex count"
        );
        assert!(mesh.vertex_count() >= top_vertices);
    }

    #[test]
    fn every_index_is_in_range() {
        let chunk = flat_chunk();
        let mesh = mesh(&chunk, |_, _, _| false);
        let count = mesh.vertex_count() as u32;
        for index in &mesh.indices {
            assert!(*index < count, "index {index} out of range {count}");
        }
        assert_eq!(mesh.indices.len() % 6, 0, "indices must form whole quads");
    }

    #[test]
    fn a_solid_neighbour_culls_the_boundary_faces() {
        let chunk = flat_chunk();
        let open = mesh(&chunk, |_, _, _| false);
        let enclosed = mesh(&chunk, |_, _, _| true);
        // With every neighbour solid, the outer faces are culled, so fewer vertices.
        assert!(enclosed.vertex_count() <= open.vertex_count());
    }

    #[test]
    fn ambient_occlusion_is_within_range() {
        let chunk = flat_chunk();
        let mesh = mesh(&chunk, |_, _, _| false);
        for vertex in 0..mesh.vertex_count() {
            let ao = mesh.vertices[vertex * FLOATS_PER_VERTEX + 6];
            assert!((0.0..=1.0).contains(&ao), "ao out of range: {ao}");
        }
    }

    #[test]
    fn an_empty_chunk_meshes_to_nothing() {
        let config = TerrainConfig {
            seed: 1,
            base_height: 1,
            amplitude: 0,
            sea_level: 0,
            height: 8,
            octaves: 1,
            warp: 0.0,
            default_biome: "plains".to_string(),
        };
        let chunk = generate_chunk(
            &config,
            &crate::biome::BiomeRegistry::new("plains"),
            ChunkPos { x: 0, z: 0 },
        );
        // Bedrock at y=0 still meshes, but only a handful of quads. The surrounding chunks count
        // as solid, so corner AO splits the top face's rim off from the interior (one interior
        // quad, four edges and four corners) instead of merging flat.
        let mesh = mesh(&chunk, |_, _, _| true);
        assert!(mesh.vertex_count() <= 16 * 4);
    }

    #[test]
    fn an_isolated_block_emits_both_faces_on_every_axis() {
        // A single block must show all six faces. The slice sweep used to `continue` after the
        // positive face, so a one-block-thick wall, floor or island never emitted its opposite
        // face and disappeared when viewed from that side.
        let mut chunk = empty_chunk(8);
        put(&mut chunk, 8, 4, 8, STONE);
        let mesh = mesh(&chunk, |_, _, _| false);
        assert_eq!(mesh.vertex_count(), 6 * 4, "expected all six faces");
        assert_eq!(mesh.triangle_count(), 12);
    }

    #[test]
    fn ambient_occlusion_is_computed_per_voxel_before_merging() {
        // A pillar standing on a flat floor darkens the floor cells around it. When the merge key
        // ignores AO the whole floor collapses into one quad whose only AO samples are the outer
        // corners, so every vertex reads as fully open and the pillar's shading is lost.
        let mut chunk = empty_chunk(8);
        for z in 0..CHUNK_SIZE {
            for x in 0..CHUNK_SIZE {
                put(&mut chunk, x, 0, z, STONE);
            }
        }
        for y in 1..4 {
            put(&mut chunk, 8, y, 8, STONE);
        }
        let mesh = mesh(&chunk, |_, _, _| false);
        let dark =
            (0..mesh.vertex_count()).any(|v| mesh.vertices[v * FLOATS_PER_VERTEX + 6] < 0.99);
        assert!(dark, "floor next to a pillar must receive corner AO");
    }
}
