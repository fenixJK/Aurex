-- Dully176's Setup v3 Tad Alt 2 Bamboo pattern, for its custom arrival point.
local steps = {}
return {
    configure = function(settings)
        local size = (settings.scale or 100) / 100
        local forward = settings['invert-fb'] and 'backward' or 'forward'
        local back = settings['invert-fb'] and 'forward' or 'backward'
        local left = settings['invert-lr'] and 'right' or 'left'
        local right = settings['invert-lr'] and 'left' or 'right'
        local function walk(tiles, direction)
            return {kind = 'walk', tiles = tiles, direction = direction, tool = true}
        end
        steps = {
            walk(11 * size, forward), walk(1.5, right), walk(9.5 * size, back),
            walk(13.5 * size, left), walk(1.5, forward), walk(10 * size, right),
            {kind = 'cycle_end'}
        }
        return {}
    end,
    next = function(view)
        return steps[view.completed_steps % #steps + 1]
    end
}
