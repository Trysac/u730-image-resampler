# Run the pass with the smaller intermediate first

Status: accepted (generated, pending human review)

## Context

Two passes need an image between them. With a fixed order, a 1 x 30000 source resized to 30000 x 1 needs 900 million
pixels there, although the source and the result have 30000 each. The `max_pixels` limit did not cover that image.

## Decision

Compute the size of the intermediate image for both orders, run the order with fewer pixels, and apply `max_pixels` to
it.

## Consequences

Memory stays bounded for every accepted input. Both orders give the same result up to `float` rounding. A few extreme
shapes whose smaller intermediate is still above the limit are refused with `TooManyPixels`.
