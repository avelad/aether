# stb_image

`stb_image.h` v2.30, verbatim from
[nothings/stb](https://github.com/nothings/stb) at commit
`003501f6d7a8668ce8b6d875e34dd97ad0d5d5b5`. Dual-licensed MIT / public domain
(see the end of the header), so it can ship in a GPL-3.0 image.

Only its JPEG decoder is compiled, by `components/image_decode/jpeg_progressive.c`,
for the progressive JPEGs that the P4's JPEG engine and TJPGD both refuse.
To sync, replace the header with a newer release and update the commit above.
