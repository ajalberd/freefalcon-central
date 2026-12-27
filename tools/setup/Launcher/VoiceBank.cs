using System.Buffers.Binary;
using System.IO;
using System.Security.Cryptography;
using Microsoft.Win32.SafeHandles;

namespace FreeFalcon.Setup;

// Layout and expected digest of the converted radio bank sounds\falcon_pcm.tlk.
// The bytes in [VariableStart, VariableStart + VariableLength) are the PCM payload of the first clip.
internal sealed record VoiceSpec(int Clips, long Size, long VariableStart, int VariableLength, string Sha256);

// Integrity check for the converted radio bank. st80conv.exe is not deterministic: the first clip's payload
// (only its first 1,919 of 2,880 bytes differed in 12 observed launch environments) changes between runs
// while every other byte is identical. The likely cause, not proven, is that the first decoder call reads
// uninitialized process state.
// A SHA-256 over the whole file therefore rejects valid banks. This check keeps the exact size, header,
// index and block layout, and a strict SHA-256 over every byte except the first clip's payload.
// Limits: the first clip's samples are not authenticated. Only its length and position are checked.
// Every other file is still verified as a whole by Deployment.CheckHash and Central.VerifyCopy.
// All callers go through Deployment.CheckFiles, so install, verify, registration and launcher startup agree.
internal static class VoiceBank
{
    private const int Header = 12, BlockHeader = 8, Chunk = 1 << 20;

    internal static readonly VoiceSpec Pinned = new(31322, 479036676, 125308, 2880,
        "9F3620A5D85E42FED3B9291480358C679B7411314F0DD9F090EE30EAAF624C61");

    internal static void Verify(string path, VoiceSpec? spec = null)
    {
        spec ??= Pinned;
        if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint))
            throw new InvalidDataException($"Unexpected link at {path}.");
        using var file = File.OpenHandle(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        long size = RandomAccess.GetLength(file);
        if (size != spec.Size)
            throw Fail(path, $"expected {spec.Size} bytes, found {size}");

        // Header, index and the chain of clip blocks.
        var index = new byte[Header + 4 * spec.Clips];
        Read(file, index, 0, path);
        if (BinaryPrimitives.ReadInt32LittleEndian(index) != spec.Clips ||
            BinaryPrimitives.ReadInt32LittleEndian(index.AsSpan(4)) != 0 ||
            BinaryPrimitives.ReadInt32LittleEndian(index.AsSpan(8)) != 0)
            throw Fail(path, "unexpected header");
        long next = index.Length;
        var block = new byte[BlockHeader];
        for (int i = 0; i < spec.Clips; i++)
        {
            long offset = BinaryPrimitives.ReadInt32LittleEndian(index.AsSpan(Header + 4 * i));
            if (offset != next) throw Fail(path, $"unexpected index entry {i}");
            Read(file, block, offset, path);
            uint length = BinaryPrimitives.ReadUInt32LittleEndian(block);
            if (length == 0 || length != BinaryPrimitives.ReadUInt32LittleEndian(block.AsSpan(4)))
                throw Fail(path, $"unexpected block header {i}");
            if (i == 0 && (offset + BlockHeader != spec.VariableStart || length != spec.VariableLength))
                throw Fail(path, "unexpected first clip layout");
            next = offset + BlockHeader + length;
            if (next > size) throw Fail(path, $"clip {i} ends past the end of the file");
        }
        if (next != size) throw Fail(path, "unexpected data after the last clip");

        // Strict digest of everything except the first clip's payload.
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        var buffer = new byte[Chunk];
        long position = 0, resume = spec.VariableStart + spec.VariableLength;
        while (position < size)
        {
            if (position == spec.VariableStart) position = resume;
            long limit = position < spec.VariableStart ? spec.VariableStart : size;
            int count = (int)Math.Min(Chunk, limit - position);
            Read(file, buffer.AsSpan(0, count), position, path);
            hash.AppendData(buffer, 0, count);
            position += count;
        }
        if (!Convert.ToHexString(hash.GetHashAndReset()).Equals(spec.Sha256, StringComparison.OrdinalIgnoreCase))
            throw Fail(path, "the data outside the first clip does not match the expected SHA-256");
    }

    private static void Read(SafeFileHandle file, Span<byte> buffer, long offset, string path)
    {
        if (RandomAccess.Read(file, buffer, offset) != buffer.Length)
            throw Fail(path, "unexpected end of file");
    }

    private static InvalidDataException Fail(string path, string reason) =>
        new($"Radio voice bank verification failed at {path}: {reason}.");
}
