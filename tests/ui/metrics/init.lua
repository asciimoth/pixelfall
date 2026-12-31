game.name = "Frame metrics test"

local checked = false
-- The first character notification arrives after the host selects its snapshot.
function window.on_characters()
  window.frame_metrics = true
end

function window.on_preview(f)
  assert(f.tick == f.verified)
  if not checked then
    assert(f.digest and #f.digest == 16 and f.digest ~= "0000000000000000")
    assert(f.active and f.active_cells and not f.players)
    assert(not f.debug_right and not f.debug_bottom)
    if f.verified == 0 then return end
    checked = true
    window.frame_metrics = false
    window.debug_render = true
  else
    assert(not (f.digest or f.active or f.active_cells or f.step_us or f.rtt))
    assert(f.debug_right < f.width and f.debug_bottom < f.height)
  end
end
