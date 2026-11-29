#include "TestFramework.hpp"

#include "DirectoryUsage.hpp"

/* The per-directory aggregation this covers lived interleaved with wxTreeList
   calls in FilePanel's scan loop, where its ancestor walk could be made to
   spin forever - see the trailing-slash test. Pure path arithmetic: nothing
   here touches a disk. */

TEST_CASE(DirectoryUsageCreditsTheDirectoryAndEveryAncestorUpToTheRoot)
{
    DirectoryUsage usage("C:/data");
    usage.AddFile("C:/data/a/b", 100);
    usage.AddFile("C:/data/a", 10);
    usage.AddFile("C:/data", 1);

    EXPECT_TRUE(usage.Find("C:/data/a/b")->bytes == 100);
    EXPECT_TRUE(usage.Find("C:/data/a")->bytes == 110);
    EXPECT_TRUE(usage.Find("C:/data")->bytes == 111);
    EXPECT_TRUE(usage.TotalBytes() == 111);
    EXPECT_TRUE(usage.FileCount() == 3);
}

TEST_CASE(DirectoryUsageCountsOnlyDirectFilesPerDirectory)
{
    DirectoryUsage usage("C:/data");
    usage.AddFile("C:/data/a", 1);
    usage.AddFile("C:/data/a", 2);
    usage.AddFile("C:/data/a/b", 4);

    EXPECT_TRUE(usage.Find("C:/data/a")->direct_files == 2);
    EXPECT_TRUE(usage.Find("C:/data/a/b")->direct_files == 1);
    EXPECT_TRUE(usage.Find("C:/data")== nullptr || usage.Find("C:/data")->direct_files == 0);
}

TEST_CASE(ATrailingSeparatorOnTheRootDoesNotHangTheAncestorWalk)
{
    /* The old loop compared canonical directories against the root as typed,
       so "C:/data/" never matched "C:/data" and the walk ran to the drive
       root - whose parent is itself, forever, on the UI thread. */
    DirectoryUsage usage("C:/data/");
    usage.AddFile("C:/data/a", 100);

    EXPECT_TRUE(usage.Find("C:/data")->bytes == 100);
    EXPECT_TRUE(usage.Find("C:/")== nullptr);
    EXPECT_TRUE(usage.TotalBytes() == 100);
}

TEST_CASE(ADirectoryOutsideTheRootStopsAtTheFilesystemRootInsteadOfSpinning)
{
    DirectoryUsage usage("D:/elsewhere");
    usage.AddFile("C:/data/a", 8);

    /* Wrong input, but it returns: the walk stops when a parent equals its
       child, and the file still counts in the totals. */
    EXPECT_TRUE(usage.TotalBytes() == 8);
    EXPECT_TRUE(usage.Find("C:/data")->bytes == 8);
}

TEST_CASE(DotSegmentsAndSeparatorSpellingsShareOneKey)
{
    DirectoryUsage usage("C:/data");
    usage.AddFile("C:/data/./a", 5);
    usage.AddFile("C:/data/b/../a", 7);

    EXPECT_TRUE(usage.Find("C:/data/a")->bytes == 12);
    EXPECT_TRUE(usage.Find("C:/data/a")->direct_files == 2);
    EXPECT_TRUE(DirectoryUsage::NormalizePath("C:/data/a/") == DirectoryUsage::NormalizePath("C:/data/a"));
}
