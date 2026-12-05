-- Dully176's Setup v3 Tad Alt 2 Pine Tree pattern, for its custom arrival point.
local function walk(tiles, direction)
    return {kind = 'walk', tiles = tiles, direction = direction, tool = true, settle_ms = 30}
end
local steps = {
    walk(27, 'forward'), walk(1.5, 'backward'), walk(2, 'left'),
    walk(19, 'backward'), walk(18, 'left'), walk(2, 'backward'),
    walk(18, 'right'), {kind = 'cycle_end'}
}
return {
    configure = function() return {} end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
