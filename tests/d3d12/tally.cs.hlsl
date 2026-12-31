// Adds one to element 0 of u0 a thread group (predication.c), so dispatches count themselves.
// embedded_cs.py adds its root signature, a table of u0.
RWStructuredBuffer<uint> tally : register(u0);

[numthreads(1, 1, 1)]
void main()
{
    InterlockedAdd(tally[0], 1);
}
