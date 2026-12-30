# Use two-pass separable convolution with normalized weights

Status: accepted (generated, pending human review)

## Context

The specification requires high-quality image resizing with multiple filters, edge modes, alpha handling, and linear-light processing.

## Decision

Implement resize as two one-dimensional passes (horizontal then vertical) using separable filter kernels. Each pass computes normalized weights so that the sum of weights for each output pixel is 1 within floating-point tolerance.

## Consequences

This approach is efficient, easier to implement and test, and ensures constant colors are preserved exactly. The separable property allows direct comparison with a naive 2D implementation in tests. Edge handling and alpha premultiplication are applied in the 1D pass.
