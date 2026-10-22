# wxSDKEditor smoothing groups

Build-1935 source confirms two policies. With `flSGMask`, a nonzero face mask
smooths against adjacent faces sharing any bit; mask zero is hard. In legacy ID
mode, equal IDs smooth and `0xffffffff` smooths all adjacency. wxSDKEditor
generates the historical per-corner result and deduplicates identical
position/normal pairs into render vertices, splitting hard edges without
changing decoded source topology.
