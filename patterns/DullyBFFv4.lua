-- Dully176's Setup v3 main Blue Flower pattern.
local steps = {}
return {
    configure = function()
        steps = {}
        local function walk(tiles, direction)
            steps[#steps + 1] = {kind = 'walk', tiles = tiles, direction = direction, tool = true, settle_ms = 30}
        end
        walk(2.75, 'left')
        walk(1.55, 'forward')
        walk(13, 'right')
        walk(3.5, 'right')
        walk(1.5, 'forward')
        for row = 1, 2 do
            walk(5.5, 'left')
            walk(1.5, 'backward')
            walk(5.5, 'right')
            walk(1.5, 'backward')
        end
        walk(5.5, 'left')
        walk(1.5, 'forward')
        walk(5.5, 'right')
        walk(1.5, 'forward')
        walk(2.75, 'left')
        steps[#steps + 1] = {kind = 'cycle_end'}
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
